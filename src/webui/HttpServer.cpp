#include "sesame/webui/HttpServer.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>

#include <winsock2.h>
#include <ws2tcpip.h>

namespace sesame
{
    namespace
    {
        // 单次读取缓冲大小
        constexpr int READ_CHUNK = 8192;

        // 请求体上限，防止超大请求耗尽内存
        constexpr std::size_t MAX_BODY_BYTES = 1024 * 1024;

        // 请求头上限
        constexpr std::size_t MAX_HEADER_BYTES = 64 * 1024;

        // 把句柄转换回系统套接字
        SOCKET ToSocket(std::uintptr_t handle)
        {
            return static_cast<SOCKET>(handle);
        }

        // 转小写
        std::string ToLower(const std::string& text)
        {
            std::string result = text;
            std::transform(result.begin(), result.end(), result.begin(),
                           [](unsigned char character) {
                               return static_cast<char>(std::tolower(character));
                           });
            return result;
        }

        // 去掉首尾空白
        std::string Trim(const std::string& text)
        {
            const std::size_t first = text.find_first_not_of(" \t\r\n");
            if (first == std::string::npos)
            {
                return std::string();
            }
            const std::size_t last = text.find_last_not_of(" \t\r\n");
            return text.substr(first, last - first + 1);
        }

        // 按状态码取原因短语
        const char* ReasonPhrase(int statusCode)
        {
            switch (statusCode)
            {
                case 200: return "OK";
                case 204: return "No Content";
                case 400: return "Bad Request";
                case 401: return "Unauthorized";
                case 403: return "Forbidden";
                case 404: return "Not Found";
                case 405: return "Method Not Allowed";
                case 500: return "Internal Server Error";
                default: return "OK";
            }
        }

        // 百分号解码，用于把查询参数里的中文还原成 UTF-8
        std::string UrlDecode(const std::string& text)
        {
            std::string result;
            result.reserve(text.size());

            for (std::size_t index = 0; index < text.size(); ++index)
            {
                if (text[index] != '%')
                {
                    result.push_back(text[index] == '+' ? ' ' : text[index]);
                    continue;
                }
                if (index + 2 >= text.size())
                {
                    result.push_back(text[index]);
                    continue;
                }
                const auto hexToInt = [](char character) -> int {
                    if (character >= '0' && character <= '9') { return character - '0'; }
                    if (character >= 'a' && character <= 'f') { return character - 'a' + 10; }
                    if (character >= 'A' && character <= 'F') { return character - 'A' + 10; }
                    return -1;
                };
                const int high = hexToInt(text[index + 1]);
                const int low = hexToInt(text[index + 2]);
                if (high < 0 || low < 0)
                {
                    result.push_back(text[index]);
                    continue;
                }
                result.push_back(static_cast<char>((high << 4) | low));
                index += 2;
            }
            return result;
        }

        // 按扩展名猜内容类型
        std::string GuessContentType(const std::filesystem::path& path)        {
            const std::string extension = ToLower(path.extension().u8string());
            if (extension == ".html" || extension == ".htm")
            {
                return "text/html; charset=utf-8";
            }
            if (extension == ".css")
            {
                return "text/css; charset=utf-8";
            }
            if (extension == ".js")
            {
                return "application/javascript; charset=utf-8";
            }
            if (extension == ".json")
            {
                return "application/json; charset=utf-8";
            }
            if (extension == ".svg")
            {
                return "image/svg+xml";
            }
            if (extension == ".png")
            {
                return "image/png";
            }
            if (extension == ".ico")
            {
                return "image/x-icon";
            }
            return "text/plain; charset=utf-8";
        }
    }

    std::string HttpRequest::GetQueryValue(const std::string& name) const
    {
        if (query.empty())
        {
            return std::string();
        }

        std::stringstream stream(query);
        std::string pair;
        while (std::getline(stream, pair, '&'))
        {
            const std::size_t equal = pair.find('=');
            const std::string key = (equal == std::string::npos) ? pair : pair.substr(0, equal);
            if (key == name)
            {
                // 查询参数可能是百分号编码的（中文尤其常见），统一解码后再用
                return (equal == std::string::npos) ? std::string()
                                                    : UrlDecode(pair.substr(equal + 1));
            }
        }
        return std::string();
    }

    std::string HttpRequest::GetHeader(const std::string& name) const
    {
        const auto iterator = headers.find(ToLower(name));
        return (iterator == headers.end()) ? std::string() : iterator->second;
    }

    HttpReply HttpReply::Json(int statusCode, const std::string& jsonBody)
    {
        HttpReply response;
        response.statusCode = statusCode;
        response.contentType = "application/json; charset=utf-8";
        response.body = jsonBody;
        return response;
    }

    HttpReply HttpReply::Text(int statusCode, const std::string& text)
    {
        HttpReply response;
        response.statusCode = statusCode;
        response.contentType = "text/plain; charset=utf-8";
        response.body = text;
        return response;
    }

    HttpServer::HttpServer(std::string host, std::uint16_t port,
                           std::shared_ptr<ILogger> logger)
        : m_host(std::move(host)), m_port(port), m_logger(std::move(logger)),
          m_listenSocket(0), m_running(false)
    {
    }

    HttpServer::~HttpServer()
    {
        Stop();
    }

    void HttpServer::Route(const std::string& path, Handler handler)
    {
        std::lock_guard<std::mutex> guard(m_configMutex);
        m_routes[path] = std::move(handler);
    }

    void HttpServer::SetStaticRoot(std::string directory)
    {
        std::lock_guard<std::mutex> guard(m_configMutex);
        m_staticRoot = std::move(directory);
    }

    void HttpServer::SetAccessToken(std::string token)
    {
        std::lock_guard<std::mutex> guard(m_configMutex);
        m_accessToken = std::move(token);
    }

    bool HttpServer::IsRunning() const
    {
        return m_running.load();
    }

    std::uint16_t HttpServer::GetPort() const
    {
        return m_port;
    }

    bool HttpServer::Start()
    {
        if (m_running.load())
        {
            return true;
        }

        WSADATA wsaData{};
        if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0)
        {
            return false;
        }

        const SOCKET listenSocket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listenSocket == INVALID_SOCKET)
        {
            WSACleanup();
            return false;
        }

        // 端口复用，避免重启时被 TIME_WAIT 卡住
        BOOL reuse = TRUE;
        setsockopt(listenSocket, SOL_SOCKET, SO_REUSEADDR,
                   reinterpret_cast<const char*>(&reuse), sizeof(reuse));

        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(m_port);
        if (inet_pton(AF_INET, m_host.c_str(), &address.sin_addr) != 1)
        {
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        }

        if (bind(listenSocket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) ==
            SOCKET_ERROR)
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Error, "webui",
                                "bind failed on " + m_host + ":" + std::to_string(m_port) +
                                    ", code=" + std::to_string(WSAGetLastError()));
            }
            closesocket(listenSocket);
            WSACleanup();
            return false;
        }

        if (listen(listenSocket, 16) == SOCKET_ERROR)
        {
            closesocket(listenSocket);
            WSACleanup();
            return false;
        }

        m_listenSocket = static_cast<std::uintptr_t>(listenSocket);
        m_running = true;
        m_acceptThread = std::thread(&HttpServer::AcceptLoop, this);

        if (m_logger)
        {
            m_logger->Write(LogLevel::Info, "webui",
                            "http server listening on http://" + m_host + ":" +
                                std::to_string(m_port));
        }
        return true;
    }

    void HttpServer::Stop()
    {
        if (!m_running.exchange(false))
        {
            return;
        }

        if (m_listenSocket != 0)
        {
            closesocket(ToSocket(m_listenSocket));
            m_listenSocket = 0;
        }

        if (m_acceptThread.joinable())
        {
            m_acceptThread.join();
        }

        WSACleanup();
    }

    void HttpServer::AcceptLoop()
    {
        while (m_running.load())
        {
            const SOCKET client = accept(ToSocket(m_listenSocket), nullptr, nullptr);
            if (client == INVALID_SOCKET)
            {
                if (!m_running.load())
                {
                    break;
                }
                continue;
            }

            // 每个连接单独处理，处理完即关闭；WebUI 的请求都很短
            std::thread(&HttpServer::HandleClient, this,
                        static_cast<std::uintptr_t>(client))
                .detach();
        }
    }

    bool HttpServer::ParseRequest(const std::string& raw, HttpRequest& request,
                                 std::string& error)
    {
        const std::size_t headerEnd = raw.find("\r\n\r\n");
        if (headerEnd == std::string::npos)
        {
            error = "incomplete header";
            return false;
        }

        const std::string headerBlock = raw.substr(0, headerEnd);
        std::istringstream stream(headerBlock);
        std::string line;

        if (!std::getline(stream, line))
        {
            error = "missing request line";
            return false;
        }

        // 请求行：METHOD PATH HTTP/1.1
        if (!line.empty() && line.back() == '\r')
        {
            line.pop_back();
        }
        std::istringstream requestLine(line);
        std::string target;
        std::string version;
        if (!(requestLine >> request.method >> target >> version))
        {
            error = "malformed request line";
            return false;
        }

        const std::size_t questionMark = target.find('?');
        if (questionMark == std::string::npos)
        {
            request.path = target;
        }
        else
        {
            request.path = target.substr(0, questionMark);
            request.query = target.substr(questionMark + 1);
        }

        while (std::getline(stream, line))
        {
            if (!line.empty() && line.back() == '\r')
            {
                line.pop_back();
            }
            const std::size_t colon = line.find(':');
            if (colon == std::string::npos)
            {
                continue;
            }
            request.headers[ToLower(Trim(line.substr(0, colon)))] = Trim(line.substr(colon + 1));
        }

        const std::size_t bodyStart = headerEnd + 4;
        if (bodyStart < raw.size())
        {
            request.body = raw.substr(bodyStart);
        }
        return true;
    }

    std::string HttpServer::BuildResponse(const HttpReply& response)
    {
        std::ostringstream stream;
        stream << "HTTP/1.1 " << response.statusCode << ' ' << ReasonPhrase(response.statusCode)
               << "\r\n";
        stream << "Content-Type: " << response.contentType << "\r\n";
        stream << "Content-Length: " << response.body.size() << "\r\n";
        stream << "Cache-Control: no-store\r\n";
        // 只监听本机，仍然禁掉跨域嗅探
        stream << "X-Content-Type-Options: nosniff\r\n";
        stream << "Connection: close\r\n";
        stream << "\r\n";
        stream << response.body;
        return stream.str();
    }

    bool HttpServer::IsAuthorized(const HttpRequest& request) const
    {
        std::string token;
        {
            std::lock_guard<std::mutex> guard(m_configMutex);
            token = m_accessToken;
        }

        if (token.empty())
        {
            return true;
        }

        const std::string provided = request.GetQueryValue("token");
        if (provided == token)
        {
            return true;
        }

        const std::string header = request.GetHeader("authorization");
        if (header == "Bearer " + token)
        {
            return true;
        }
        return false;
    }

    bool HttpServer::TryServeStatic(const HttpRequest& request, HttpReply& response)
    {
        std::string root;
        {
            std::lock_guard<std::mutex> guard(m_configMutex);
            root = m_staticRoot;
        }

        if (root.empty())
        {
            return false;
        }

        // 只有 GET/HEAD 走静态文件
        if (request.method != "GET" && request.method != "HEAD")
        {
            return false;
        }

        std::string relative = request.path;
        if (relative == "/" || relative.empty())
        {
            relative = "/index.html";
        }

        // 拒绝路径穿越
        if (relative.find("..") != std::string::npos)
        {
            return false;
        }

        const std::filesystem::path base = std::filesystem::u8path(root);
        const std::filesystem::path candidate =
            base / std::filesystem::u8path(relative.substr(1));

        std::error_code code;
        if (!std::filesystem::is_regular_file(candidate, code))
        {
            return false;
        }

        std::ifstream stream(candidate, std::ios::binary);
        if (!stream.is_open())
        {
            return false;
        }

        std::ostringstream buffer;
        buffer << stream.rdbuf();

        response.statusCode = 200;
        response.contentType = GuessContentType(candidate);
        response.body = buffer.str();
        return true;
    }

    void HttpServer::HandleClient(std::uintptr_t clientSocket)
    {
        const SOCKET client = ToSocket(clientSocket);

        // 简单超时，避免慢连接长期占用线程
        DWORD timeoutMs = 5000;
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO,
                   reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));

        std::string buffer;
        std::vector<char> chunk(READ_CHUNK);
        std::size_t expectedTotal = 0;
        bool headerComplete = false;

        while (true)
        {
            const int received = recv(client, chunk.data(), READ_CHUNK, 0);
            if (received <= 0)
            {
                break;
            }
            buffer.append(chunk.data(), static_cast<std::size_t>(received));

            if (!headerComplete)
            {
                if (buffer.size() > MAX_HEADER_BYTES)
                {
                    break;
                }

                const std::size_t headerEnd = buffer.find("\r\n\r\n");
                if (headerEnd != std::string::npos)
                {
                    headerComplete = true;

                    // 依据 Content-Length 决定还要读多少
                    std::size_t contentLength = 0;
                    const std::string lower = ToLower(buffer.substr(0, headerEnd));
                    const std::size_t lengthPosition = lower.find("content-length:");
                    if (lengthPosition != std::string::npos)
                    {
                        const std::size_t valueStart = lengthPosition + 15;
                        const std::size_t valueEnd = lower.find("\r\n", valueStart);
                        try
                        {
                            contentLength = static_cast<std::size_t>(
                                std::stoull(Trim(lower.substr(valueStart, valueEnd - valueStart))));
                        }
                        catch (...)
                        {
                            contentLength = 0;
                        }
                    }

                    if (contentLength > MAX_BODY_BYTES)
                    {
                        break;
                    }
                    expectedTotal = headerEnd + 4 + contentLength;
                }
            }

            if (headerComplete && buffer.size() >= expectedTotal)
            {
                break;
            }
        }

        HttpReply response;
        if (!headerComplete)
        {
            response = HttpReply::Text(400, "bad request");
        }
        else
        {
            HttpRequest request;
            std::string error;
            if (!ParseRequest(buffer, request, error))
            {
                response = HttpReply::Text(400, error);
            }
            else if (!IsAuthorized(request))
            {
                response = HttpReply::Text(401, "unauthorized");
            }
            else
            {
                Handler handler;
                {
                    std::lock_guard<std::mutex> guard(m_configMutex);
                    const auto iterator = m_routes.find(request.path);
                    if (iterator != m_routes.end())
                    {
                        handler = iterator->second;
                    }
                }

                if (handler)
                {
                    try
                    {
                        response = handler(request);
                    }
                    catch (const std::exception& exception)
                    {
                        response = HttpReply::Text(
                            500, std::string("handler error: ") + exception.what());
                    }
                }
                else if (!TryServeStatic(request, response))
                {
                    response = HttpReply::Text(404, "not found");
                }
            }
        }

        const std::string payload = BuildResponse(response);
        std::size_t sent = 0;
        while (sent < payload.size())
        {
            const int written = send(client, payload.data() + sent,
                                     static_cast<int>(payload.size() - sent), 0);
            if (written <= 0)
            {
                break;
            }
            sent += static_cast<std::size_t>(written);
        }

        closesocket(client);
    }
}
