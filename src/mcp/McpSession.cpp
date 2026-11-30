#include "sesame/mcp/McpSession.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace
{
    // 协商用的协议版本
    const char* kProtocolVersion = "2024-11-05";

    // 客户端自述名称
    const char* kClientName = "sesamebot";

    // 客户端自述版本
    const char* kClientVersion = "0.1.0";

    // 等子进程输出时的轮询间隔
    const DWORD kPollMilliseconds = 15;

    // 单次读取块大小
    const DWORD kReadChunk = 8192;

    // 诊断用的噪声截断长度
    const std::size_t kNoiseLimit = 160;

    // UTF-8 转宽字符
    std::wstring Widen(const std::string& text)
    {
        if (text.empty())
        {
            return std::wstring();
        }
        const int length = MultiByteToWideChar(CP_UTF8, 0, text.c_str(),
                                               static_cast<int>(text.size()), nullptr, 0);
        std::wstring wide(static_cast<std::size_t>(length), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), wide.data(),
                            length);
        return wide;
    }

    // 截断长文本
    std::string Truncate(const std::string& text, std::size_t limit)
    {
        if (text.size() <= limit)
        {
            return text;
        }
        return text.substr(0, limit) + "...";
    }

    // 句柄判空关闭
    void CloseHandleIfValid(HANDLE handle)
    {
        if (handle != nullptr && handle != INVALID_HANDLE_VALUE)
        {
            CloseHandle(handle);
        }
    }
}

namespace sesame
{
    std::string McpToolDescriptor::BuildModelParameters(
        const std::vector<std::string>& hostArguments, std::string& failureReason) const
    {
        if (hostArguments.empty())
        {
            return parametersJson;
        }

        auto schema = nlohmann::json::parse(parametersJson);
        auto properties = schema.find("properties");
        auto required = schema.find("required");
        for (const std::string& argument : hostArguments)
        {
            if (properties == schema.end() || !properties->is_object() ||
                !properties->contains(argument) || !properties->at(argument).is_object() ||
                !properties->at(argument).contains("type") ||
                properties->at(argument).at("type") != "string")
            {
                failureReason = "tool " + name + " must declare string parameter '" + argument + "'";
                return {};
            }
            properties->erase(argument);
            if (required != schema.end() && required->is_array())
            {
                required->erase(std::remove(required->begin(), required->end(), argument),
                                required->end());
            }
        }
        return schema.dump();
    }

    // 会话的全部可变状态与进程句柄
    class McpSession::Impl
    {
    public:
        // 以命令行、工作目录与超时构造
        Impl(std::string command, std::string workingDirectory, int timeoutSeconds)
            : m_command(std::move(command)), m_workingDirectory(std::move(workingDirectory)),
              m_timeoutSeconds(timeoutSeconds > 0 ? timeoutSeconds : 120)
        {
        }

        // 析构时收尾
        ~Impl()
        {
            Stop();
        }

        // 启动子进程并完成握手
        bool Start(std::string& failureReason)
        {
            std::lock_guard<std::mutex> guard(m_mutex);
            return StartLocked(failureReason);
        }

        // 取工具清单
        bool ListTools(std::vector<McpToolDescriptor>& tools, std::string& failureReason)
        {
            std::lock_guard<std::mutex> guard(m_mutex);
            if (!EnsureStartedLocked(failureReason) || !ListToolsLocked(failureReason))
            {
                return false;
            }
            tools = *m_descriptors;
            return true;
        }

        // 调用方持锁。清单只适用于当前子进程。
        bool ListToolsLocked(std::string& failureReason)
        {
            nlohmann::json result;
            if (!RequestLocked("tools/list", nlohmann::json::object(), result, failureReason))
            {
                return false;
            }

            const auto iterator = result.find("tools");
            if (iterator == result.end() || !iterator->is_array())
            {
                failureReason = "tools/list returned no tools array";
                return false;
            }

            std::vector<McpToolDescriptor> tools;
            for (const auto& item : *iterator)
            {
                if (!item.is_object() || !item.contains("name") || !item.at("name").is_string())
                {
                    continue;
                }
                McpToolDescriptor descriptor;
                descriptor.name = item.value("name", std::string());
                if (descriptor.name.empty())
                {
                    continue;
                }
                const auto description = item.find("description");
                if (description != item.end() && description->is_string())
                {
                    descriptor.description = description->get<std::string>();
                }
                const auto schema = item.find("inputSchema");
                if (schema != item.end() && schema->is_object())
                {
                    descriptor.parametersJson = schema->dump(-1, ' ', false);
                }
                else
                {
                    descriptor.parametersJson = "{}";
                }
                tools.push_back(std::move(descriptor));
            }
            m_descriptors = std::move(tools);
            return true;
        }

        bool ValidateHostArgumentsLocked(const std::string& toolName,
                                         const std::vector<std::string>& hostArguments,
                                         std::string& failureReason)
        {
            if (!m_descriptors && !ListToolsLocked(failureReason))
            {
                return false;
            }
            const auto descriptor = std::find_if(m_descriptors->begin(), m_descriptors->end(),
                [&toolName](const McpToolDescriptor& tool) { return tool.name == toolName; });
            if (descriptor == m_descriptors->end())
            {
                failureReason = "tools/list did not return tool " + toolName;
                return false;
            }
            return !descriptor->BuildModelParameters(hostArguments, failureReason).empty();
        }

        // 调用一个远端工具
        bool CallTool(const std::string& toolName, const std::string& argumentsJson,
                      McpCallResult& result, std::string& failureReason,
                      const std::vector<std::string>& hostArguments)
        {
            std::lock_guard<std::mutex> guard(m_mutex);
            if (!EnsureStartedLocked(failureReason))
            {
                return false;
            }
            if (!hostArguments.empty() &&
                !ValidateHostArgumentsLocked(toolName, hostArguments, failureReason))
            {
                return false;
            }

            // 参数为空按空对象发；不是对象则直接判错，免得服务器端报得含糊
            nlohmann::json arguments = nlohmann::json::object();
            if (!argumentsJson.empty())
            {
                try
                {
                    const nlohmann::json parsed = nlohmann::json::parse(argumentsJson);
                    if (!parsed.is_object())
                    {
                        failureReason = "arguments must be a json object";
                        return false;
                    }
                    arguments = parsed;
                }
                catch (...)
                {
                    failureReason = "invalid arguments json";
                    return false;
                }
            }

            nlohmann::json params;
            params["name"] = toolName;
            params["arguments"] = arguments;

            nlohmann::json raw;
            if (!RequestLocked("tools/call", params, raw, failureReason))
            {
                return false;
            }

            result = McpCallResult();
            const auto errorFlag = raw.find("isError");
            if (errorFlag != raw.end() && errorFlag->is_boolean())
            {
                result.failed = errorFlag->get<bool>();
            }

            const auto content = raw.find("content");
            if (content != raw.end() && content->is_array())
            {
                for (const auto& block : *content)
                {
                    const std::string type = block.value("type", std::string());
                    if (type == "text")
                    {
                        const std::string piece = block.value("text", std::string());
                        if (piece.empty())
                        {
                            continue;
                        }
                        if (!result.text.empty())
                        {
                            result.text += "\n";
                        }
                        result.text += piece;
                    }
                    else if (type == "image")
                    {
                        const std::string data = block.value("data", std::string());
                        if (data.empty())
                        {
                            continue;
                        }
                        const std::string mime =
                            block.value("mimeType", std::string("image/jpeg"));
                        result.imageUrls.push_back("data:" + mime + ";base64," + data);
                    }
                }
            }

            // 没有文本块时退回结构化结果，别让模型收到空消息
            if (result.text.empty())
            {
                const auto structured = raw.find("structuredContent");
                if (structured != raw.end() && !structured->is_null())
                {
                    result.text = structured->dump(-1, ' ', false);
                }
            }
            if (result.text.empty())
            {
                result.text = result.failed ? "mcp tool reported an error" : "ok";
            }
            return true;
        }

        // 子进程是否还活着
        bool IsRunning() const
        {
            std::lock_guard<std::mutex> guard(m_mutex);
            return IsAlive();
        }

        // 终止子进程并复位通道
        void Stop()
        {
            std::lock_guard<std::mutex> guard(m_mutex);
            StopLocked();
        }

    private:
        // 真正的启动实现，调用方已持锁
        bool StartLocked(std::string& failureReason)
        {
            StopLocked();

            if (m_command.empty())
            {
                failureReason = "empty command";
                return false;
            }

            // 两个方向各一对管道；父进程这一端不继承
            SECURITY_ATTRIBUTES attributes = {};
            attributes.nLength = sizeof(attributes);
            attributes.bInheritHandle = TRUE;

            HANDLE childStdinRead = nullptr;
            HANDLE parentStdinWrite = nullptr;
            HANDLE parentStdoutRead = nullptr;
            HANDLE childStdoutWrite = nullptr;
            if (!CreatePipe(&childStdinRead, &parentStdinWrite, &attributes, 0) ||
                !CreatePipe(&parentStdoutRead, &childStdoutWrite, &attributes, 0))
            {
                CloseHandleIfValid(childStdinRead);
                CloseHandleIfValid(parentStdinWrite);
                CloseHandleIfValid(parentStdoutRead);
                CloseHandleIfValid(childStdoutWrite);
                failureReason = "CreatePipe failed";
                return false;
            }
            SetHandleInformation(parentStdinWrite, HANDLE_FLAG_INHERIT, 0);
            SetHandleInformation(parentStdoutRead, HANDLE_FLAG_INHERIT, 0);

            // 子进程 stderr 丢进 NUL：服务器日志写满管道会把子进程卡死
            HANDLE nulDevice = CreateFileW(L"NUL", GENERIC_WRITE,
                                           FILE_SHARE_READ | FILE_SHARE_WRITE, &attributes,
                                           OPEN_EXISTING, 0, nullptr);

            STARTUPINFOW startup = {};
            startup.cb = sizeof(startup);
            startup.dwFlags = STARTF_USESTDHANDLES;
            startup.hStdInput = childStdinRead;
            startup.hStdOutput = childStdoutWrite;
            startup.hStdError = nulDevice != INVALID_HANDLE_VALUE ? nulDevice : childStdoutWrite;

            PROCESS_INFORMATION process = {};
            const std::wstring wideCommand = Widen(m_command);
            std::vector<wchar_t> commandBuffer(wideCommand.begin(), wideCommand.end());
            commandBuffer.push_back(L'\0');
            const std::wstring wideDirectory = Widen(m_workingDirectory);

            const BOOL created = CreateProcessW(
                nullptr, commandBuffer.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                wideDirectory.empty() ? nullptr : wideDirectory.c_str(), &startup, &process);

            CloseHandleIfValid(childStdinRead);
            CloseHandleIfValid(childStdoutWrite);
            if (nulDevice != INVALID_HANDLE_VALUE)
            {
                CloseHandle(nulDevice);
            }

            if (!created)
            {
                CloseHandleIfValid(parentStdinWrite);
                CloseHandleIfValid(parentStdoutRead);
                failureReason = "CreateProcess failed, code=" + std::to_string(GetLastError());
                return false;
            }

            CloseHandleIfValid(process.hThread);
            m_process = process.hProcess;
            m_stdinWrite = parentStdinWrite;
            m_stdoutRead = parentStdoutRead;
            m_stdoutBuffer.clear();
            m_nextId = 1;
            m_lastNoise.clear();

            // 握手：initialize → notifications/initialized
            nlohmann::json initParams;
            initParams["protocolVersion"] = kProtocolVersion;
            initParams["capabilities"] = nlohmann::json::object();
            initParams["clientInfo"]["name"] = kClientName;
            initParams["clientInfo"]["version"] = kClientVersion;

            nlohmann::json initResult;
            if (!RequestLocked("initialize", initParams, initResult, failureReason))
            {
                StopLocked();
                return false;
            }

            nlohmann::json notification;
            notification["jsonrpc"] = "2.0";
            notification["method"] = "notifications/initialized";
            if (!SendLocked(notification, failureReason))
            {
                StopLocked();
                return false;
            }
            return true;
        }

        // 没起就起
        bool EnsureStartedLocked(std::string& failureReason)
        {
            if (IsAlive())
            {
                return true;
            }
            return StartLocked(failureReason);
        }

        // 子进程存活判定
        bool IsAlive() const
        {
            if (m_process == nullptr)
            {
                return false;
            }
            DWORD code = 0;
            if (!GetExitCodeProcess(m_process, &code))
            {
                return false;
            }
            return code == STILL_ACTIVE;
        }

        // 发请求并等应答，通知一律丢弃
        bool RequestLocked(const std::string& method, const nlohmann::json& params,
                           nlohmann::json& result, std::string& failureReason)
        {
            const std::int64_t id = m_nextId++;
            m_lastNoise.clear();

            nlohmann::json message;
            message["jsonrpc"] = "2.0";
            message["id"] = id;
            message["method"] = method;
            message["params"] = params;
            if (!SendLocked(message, failureReason))
            {
                return false;
            }

            const auto deadline = std::chrono::steady_clock::now() +
                                  std::chrono::seconds(m_timeoutSeconds);

            for (;;)
            {
                std::string line;
                if (!ReadLineLocked(line, deadline, failureReason))
                {
                    return false;
                }

                nlohmann::json response;
                try
                {
                    response = nlohmann::json::parse(line);
                }
                catch (...)
                {
                    if (m_lastNoise.empty())
                    {
                        m_lastNoise = Truncate(line, kNoiseLimit);
                    }
                    continue;
                }

                const auto idIterator = response.find("id");
                if (idIterator == response.end() || !idIterator->is_number_integer() ||
                    idIterator->get<std::int64_t>() != id)
                {
                    continue;
                }

                const auto errorIterator = response.find("error");
                if (errorIterator != response.end() && errorIterator->is_object())
                {
                    failureReason = "mcp error: " +
                                    errorIterator->value("message", std::string("unknown"));
                    return false;
                }

                const auto resultIterator = response.find("result");
                if (resultIterator == response.end())
                {
                    failureReason = "mcp response has no result";
                    return false;
                }
                result = *resultIterator;
                return true;
            }
        }

        // 写一行 JSON
        bool SendLocked(const nlohmann::json& message, std::string& failureReason)
        {
            if (m_stdinWrite == nullptr)
            {
                failureReason = "server stdin is closed";
                return false;
            }

            const std::string payload = message.dump(-1, ' ', false) + "\n";
            std::size_t written = 0;
            while (written < payload.size())
            {
                DWORD chunk = 0;
                if (!WriteFile(m_stdinWrite, payload.data() + written,
                               static_cast<DWORD>(payload.size() - written), &chunk, nullptr) ||
                    chunk == 0)
                {
                    failureReason = "write to server failed, code=" +
                                    std::to_string(GetLastError());
                    return false;
                }
                written += chunk;
            }
            return true;
        }

        // 读一行 JSON，带超时与存活检查
        bool ReadLineLocked(std::string& line,
                            const std::chrono::steady_clock::time_point& deadline,
                            std::string& failureReason)
        {
            for (;;)
            {
                const std::size_t newline = m_stdoutBuffer.find('\n');
                if (newline != std::string::npos)
                {
                    line = m_stdoutBuffer.substr(0, newline);
                    m_stdoutBuffer.erase(0, newline + 1);
                    if (!line.empty() && line.back() == '\r')
                    {
                        line.pop_back();
                    }
                    if (line.empty())
                    {
                        continue;
                    }
                    return true;
                }

                if (m_stdoutRead == nullptr)
                {
                    failureReason = "server stdout is closed";
                    return false;
                }

                DWORD available = 0;
                if (!PeekNamedPipe(m_stdoutRead, nullptr, 0, nullptr, &available, nullptr))
                {
                    failureReason = "server pipe broke, code=" +
                                    std::to_string(GetLastError());
                    return false;
                }

                if (available > 0)
                {
                    char buffer[kReadChunk];
                    DWORD read = 0;
                    if (!ReadFile(m_stdoutRead, buffer, kReadChunk, &read, nullptr) || read == 0)
                    {
                        failureReason = "server pipe closed";
                        return false;
                    }
                    m_stdoutBuffer.append(buffer, read);
                    continue;
                }

                if (!IsAlive())
                {
                    failureReason = "server process exited";
                    return false;
                }

                if (std::chrono::steady_clock::now() >= deadline)
                {
                    failureReason =
                        "timeout after " + std::to_string(m_timeoutSeconds) + "s";
                    if (!m_lastNoise.empty())
                    {
                        failureReason += ", last non-json line: " + m_lastNoise;
                    }
                    return false;
                }

                Sleep(kPollMilliseconds);
            }
        }

        // 关句柄并复位状态
        void StopLocked()
        {
            if (m_stdinWrite != nullptr)
            {
                CloseHandle(m_stdinWrite);
                m_stdinWrite = nullptr;
            }
            if (m_stdoutRead != nullptr)
            {
                CloseHandle(m_stdoutRead);
                m_stdoutRead = nullptr;
            }
            if (m_process != nullptr)
            {
                TerminateProcess(m_process, 0);
                WaitForSingleObject(m_process, 2000);
                CloseHandle(m_process);
                m_process = nullptr;
            }
            m_stdoutBuffer.clear();
            m_descriptors.reset();
        }

        // 子进程命令行
        std::string m_command;

        // 子进程工作目录
        std::string m_workingDirectory;

        // 单次调用超时秒数
        int m_timeoutSeconds;

        // 串行化：一个会话同时只跑一个请求；存活判定是 const 方法也要加锁，故为 mutable
        mutable std::mutex m_mutex;

        // 子进程句柄
        HANDLE m_process = nullptr;

        // 写给子进程 stdin
        HANDLE m_stdinWrite = nullptr;

        // 读子进程 stdout
        HANDLE m_stdoutRead = nullptr;

        // 还没成行的输出
        std::string m_stdoutBuffer;

        std::optional<std::vector<McpToolDescriptor>> m_descriptors;

        // 请求编号
        std::int64_t m_nextId = 1;

        // 最近一条无法解析成 JSON 的输出，超时时拿来做诊断
        std::string m_lastNoise;
    };

    McpSession::McpSession(std::string command, std::string workingDirectory, int timeoutSeconds)
        : m_impl(std::make_unique<Impl>(std::move(command), std::move(workingDirectory),
                                       timeoutSeconds))
    {
    }

    McpSession::~McpSession() = default;

    bool McpSession::Start(std::string& failureReason)
    {
        return m_impl->Start(failureReason);
    }

    bool McpSession::ListTools(std::vector<McpToolDescriptor>& tools, std::string& failureReason)
    {
        return m_impl->ListTools(tools, failureReason);
    }

    bool McpSession::CallTool(const std::string& toolName, const std::string& argumentsJson,
                              McpCallResult& result, std::string& failureReason,
                              const std::vector<std::string>& hostArguments)
    {
        return m_impl->CallTool(toolName, argumentsJson, result, failureReason, hostArguments);
    }

    bool McpSession::IsRunning() const
    {
        return m_impl->IsRunning();
    }

    void McpSession::Stop()
    {
        m_impl->Stop();
    }
}
