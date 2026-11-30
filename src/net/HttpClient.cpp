#include "sesame/net/HttpClient.h"

#include <string>

#include <windows.h>
#include <winhttp.h>

namespace sesame
{
    namespace
    {
        // 把 UTF-8 文本转换为 UTF-16，供 WinHTTP 宽字符接口使用
        std::wstring ToWideText(const std::string& text)
        {
            if (text.empty())
            {
                return std::wstring();
            }
            const int length = MultiByteToWideChar(CP_UTF8, 0, text.c_str(),
                                                   static_cast<int>(text.size()), nullptr, 0);
            if (length <= 0)
            {
                return std::wstring();
            }
            std::wstring wide(static_cast<std::size_t>(length), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                wide.data(), length);
            return wide;
        }

        // 关闭句柄的小工具，保证异常路径也能释放
        void CloseIfValid(HINTERNET handle)
        {
            if (handle != nullptr)
            {
                WinHttpCloseHandle(handle);
            }
        }

        // 把一个绝对 URL 拆成主机、端口、路径与是否加密
        bool ParseUrl(const std::string& url,
                      std::string& host,
                      unsigned short& port,
                      bool& secure,
                      std::string& pathAndQuery)
        {
            std::string working = url;

            if (working.rfind("https://", 0) == 0)
            {
                working = working.substr(8);
                secure = true;
                port = 443;
            }
            else if (working.rfind("http://", 0) == 0)
            {
                working = working.substr(7);
                secure = false;
                port = 80;
            }
            else
            {
                return false;
            }

            const std::size_t slash = working.find('/');
            std::string hostPart =
                (slash == std::string::npos) ? working : working.substr(0, slash);
            pathAndQuery = (slash == std::string::npos) ? std::string("/") : working.substr(slash);

            const std::size_t colon = hostPart.find(':');
            if (colon != std::string::npos)
            {
                try
                {
                    port = static_cast<unsigned short>(std::stoi(hostPart.substr(colon + 1)));
                }
                catch (...)
                {
                    return false;
                }
                hostPart = hostPart.substr(0, colon);
            }

            host = hostPart;
            return !host.empty();
        }
    }

    WinHttpClient::WinHttpClient(std::shared_ptr<ILogger> logger, std::uint64_t timeoutSeconds)
        : m_logger(std::move(logger)),
          m_timeoutSeconds(timeoutSeconds == 0 ? 30 : timeoutSeconds)
    {
    }

    void WinHttpClient::SetTimeoutSeconds(std::uint64_t seconds)
    {
        m_timeoutSeconds = seconds == 0 ? 30 : seconds;
    }

    std::uint64_t WinHttpClient::GetTimeoutSeconds() const
    {
        return m_timeoutSeconds;
    }

    HttpResponse WinHttpClient::Get(const std::string& url, const std::string& headers)
    {
        return Send("GET", url, std::string(), headers);
    }

    HttpResponse WinHttpClient::GetBinary(const std::string& url, const std::string& headers)
    {
        // 二进制与文本走同一条读取路径，区别只在于调用方如何解释 body
        return Send("GET", url, std::string(), headers);
    }

    HttpResponse WinHttpClient::PostJson(const std::string& url,
                                         const std::string& jsonBody,
                                         const std::string& headers)
    {
        std::string mergedHeaders = headers;
        if (mergedHeaders.find("Content-Type") == std::string::npos)
        {
            mergedHeaders += "Content-Type: application/json\r\n";
        }
        return Send("POST", url, jsonBody, mergedHeaders);
    }

    HttpResponse WinHttpClient::Send(const std::string& method,
                                     const std::string& url,
                                     const std::string& body,
                                     const std::string& headers)
    {
        HttpResponse result;

        std::string host;
        unsigned short port = 0;
        bool secure = true;
        std::string pathAndQuery;

        if (!ParseUrl(url, host, port, secure, pathAndQuery))
        {
            result.failureReason = "unsupported url: " + url;
            return result;
        }

        const std::wstring wideHost = ToWideText(host);
        const std::wstring widePath = ToWideText(pathAndQuery);
        const std::wstring wideMethod = ToWideText(method);

        HINTERNET session = WinHttpOpen(L"SesameBot/0.1",
                                        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                        WINHTTP_NO_PROXY_NAME,
                                        WINHTTP_NO_PROXY_BYPASS,
                                        0);
        if (session == nullptr)
        {
            session = WinHttpOpen(L"SesameBot/0.1",
                                  WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                  WINHTTP_NO_PROXY_NAME,
                                  WINHTTP_NO_PROXY_BYPASS,
                                  0);
        }
        if (session == nullptr)
        {
            result.failureReason = "WinHttpOpen failed";
            return result;
        }

        const int timeoutMs = static_cast<int>(m_timeoutSeconds) * 1000;
        WinHttpSetTimeouts(session, timeoutMs, timeoutMs, timeoutMs, timeoutMs);

        HINTERNET connection = WinHttpConnect(session, wideHost.c_str(), port, 0);
        if (connection == nullptr)
        {
            result.failureReason = "WinHttpConnect failed for " + host;
            CloseIfValid(session);
            return result;
        }

        HINTERNET request = WinHttpOpenRequest(connection,
                                               wideMethod.c_str(),
                                               widePath.c_str(),
                                               nullptr,
                                               WINHTTP_NO_REFERER,
                                               WINHTTP_DEFAULT_ACCEPT_TYPES,
                                               secure ? WINHTTP_FLAG_SECURE : 0);
        if (request == nullptr)
        {
            result.failureReason = "WinHttpOpenRequest failed";
            CloseIfValid(connection);
            CloseIfValid(session);
            return result;
        }

        const std::wstring wideHeaders = ToWideText(headers);

        const BOOL sent = WinHttpSendRequest(request,
                                             wideHeaders.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS
                                                                 : wideHeaders.c_str(),
                                             wideHeaders.empty() ? 0 : static_cast<DWORD>(-1L),
                                             body.empty() ? nullptr
                                                          : const_cast<char*>(body.data()),
                                             static_cast<DWORD>(body.size()),
                                             static_cast<DWORD>(body.size()),
                                             0);
        if (!sent)
        {
            result.failureReason = "WinHttpSendRequest failed, code=" +
                                   std::to_string(GetLastError());
            CloseIfValid(request);
            CloseIfValid(connection);
            CloseIfValid(session);
            return result;
        }

        if (!WinHttpReceiveResponse(request, nullptr))
        {
            result.failureReason = "WinHttpReceiveResponse failed, code=" +
                                   std::to_string(GetLastError());
            CloseIfValid(request);
            CloseIfValid(connection);
            CloseIfValid(session);
            return result;
        }

        DWORD statusCode = 0;
        DWORD codeSize = sizeof(statusCode);
        WinHttpQueryHeaders(request,
                            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX,
                            &statusCode,
                            &codeSize,
                            WINHTTP_NO_HEADER_INDEX);
        result.statusCode = static_cast<int>(statusCode);

        result.body.clear();
        char buffer[8192];
        DWORD available = 0;
        while (WinHttpQueryDataAvailable(request, &available) && available > 0)
        {
            const DWORD toRead =
                (available > sizeof(buffer)) ? static_cast<DWORD>(sizeof(buffer)) : available;
            DWORD read = 0;
            if (!WinHttpReadData(request, buffer, toRead, &read) || read == 0)
            {
                break;
            }
            result.body.append(buffer, read);
        }

        CloseIfValid(request);
        CloseIfValid(connection);
        CloseIfValid(session);

        result.succeeded = (result.statusCode >= 200 && result.statusCode < 300);
        if (!result.succeeded)
        {
            result.failureReason = "http status " + std::to_string(result.statusCode);
        }

        if (m_logger)
        {
            m_logger->Write(LogLevel::Debug, "http",
                            method + " " + host + pathAndQuery + " -> " +
                                std::to_string(result.statusCode) + " bytes=" +
                                std::to_string(result.body.size()));
        }
        return result;
    }
}
