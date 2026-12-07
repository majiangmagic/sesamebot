#include "sesame/transport/platform/WebSocketServer.h"

#include <algorithm>
#include <cstring>
#include <string>

#include <winsock2.h>
#include <ws2tcpip.h>

#include "sesame/transport/platform/Sha1Base64.h"
#include "sesame/transport/platform/WebSocketFrame.h"

namespace sesame
{
    namespace
    {
        // WebSocket 握手固定 GUID
        const char HANDSHAKE_GUID[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

        // 单次接收缓冲区大小
        constexpr int RECEIVE_CHUNK = 8192;

        // 把句柄转成系统套接字类型
        SOCKET ToSocket(SocketHandle handle)
        {
            return static_cast<SOCKET>(handle);
        }

        // 全部转成小写，便于头部字段比较
        std::string ToLowerAscii(const std::string& text)
        {
            std::string lowered = text;
            for (char& character : lowered)
            {
                if (character >= 'A' && character <= 'Z')
                {
                    character = static_cast<char>(character - 'A' + 'a');
                }
            }
            return lowered;
        }
    }

    WebSocketConnection::WebSocketConnection(SocketHandle socketHandle,
                                             std::string remoteAddress,
                                             std::string accessToken)
        : m_socketHandle(socketHandle),
          m_remoteAddress(std::move(remoteAddress)),
          m_accessToken(std::move(accessToken)),
          m_open(true)
    {
    }

    WebSocketConnection::~WebSocketConnection()
    {
        Close();
        if (m_socketHandle != 0)
        {
            closesocket(ToSocket(m_socketHandle));
            m_socketHandle = 0;
        }
    }

    const std::string& WebSocketConnection::GetRemoteAddress() const
    {
        return m_remoteAddress;
    }

    bool WebSocketConnection::IsOpen() const
    {
        return m_open.load();
    }

    bool WebSocketConnection::ReadHttpHeader(std::string& header)
    {
        const std::string terminator = "\r\n\r\n";
        std::vector<std::uint8_t> buffer;
        buffer.reserve(2048);

        // 逐块读取直到出现头部结束标记，限制总长度避免恶意占用
        while (buffer.size() < 16384)
        {
            const std::string current(buffer.begin(), buffer.end());
            if (current.find(terminator) != std::string::npos)
            {
                header = current;
                return true;
            }

            std::vector<std::uint8_t> chunk(RECEIVE_CHUNK);
            const int received = recv(ToSocket(m_socketHandle),
                                      reinterpret_cast<char*>(chunk.data()),
                                      RECEIVE_CHUNK,
                                      0);
            if (received <= 0)
            {
                return false;
            }
            buffer.insert(buffer.end(), chunk.begin(), chunk.begin() + received);
        }

        return false;
    }

    bool WebSocketConnection::ExtractWebSocketKey(const std::string& header, std::string& key)
    {
        const std::string lowered = ToLowerAscii(header);
        const std::string field = "sec-websocket-key:";
        const std::size_t position = lowered.find(field);
        if (position == std::string::npos)
        {
            return false;
        }

        std::size_t start = position + field.size();
        while (start < header.size() && (header[start] == ' ' || header[start] == '\t'))
        {
            ++start;
        }

        const std::size_t end = header.find("\r\n", start);
        if (end == std::string::npos)
        {
            return false;
        }

        key = header.substr(start, end - start);
        while (!key.empty() && (key.back() == ' ' || key.back() == '\t'))
        {
            key.pop_back();
        }
        return !key.empty();
    }

    bool WebSocketConnection::IsAuthorized(const std::string& header) const
    {
        if (m_accessToken.empty())
        {
            return true;
        }

        const std::string lowered = ToLowerAscii(header);
        const std::string field = "authorization:";
        const std::size_t position = lowered.find(field);
        if (position == std::string::npos)
        {
            return false;
        }

        std::size_t start = position + field.size();
        while (start < header.size() && (header[start] == ' ' || header[start] == '\t'))
        {
            ++start;
        }
        const std::size_t end = header.find("\r\n", start);
        if (end == std::string::npos)
        {
            return false;
        }

        std::string value = header.substr(start, end - start);
        const std::string bearer = "Bearer ";
        if (value.rfind(bearer, 0) == 0)
        {
            value = value.substr(bearer.size());
        }
        while (!value.empty() && (value.back() == ' ' || value.back() == '\t'))
        {
            value.pop_back();
        }
        return value == m_accessToken;
    }

    std::string WebSocketConnection::ComputeAcceptValue(const std::string& clientKey)
    {
        const std::string material = clientKey + HANDSHAKE_GUID;
        const std::vector<std::uint8_t> digest = Sha1Digest::Compute(material);
        return Base64Codec::Encode(digest);
    }

    bool WebSocketConnection::PerformHandshake()
    {
        std::string header;
        if (!ReadHttpHeader(header))
        {
            m_open = false;
            return false;
        }

        if (!IsAuthorized(header))
        {
            const std::string response =
                "HTTP/1.1 401 Unauthorized\r\n"
                "Content-Length: 0\r\n"
                "Connection: close\r\n\r\n";
            const std::vector<std::uint8_t> bytes(response.begin(), response.end());
            SendAll(bytes);
            m_open = false;
            return false;
        }

        std::string clientKey;
        if (!ExtractWebSocketKey(header, clientKey))
        {
            const std::string response =
                "HTTP/1.1 400 Bad Request\r\n"
                "Content-Length: 0\r\n"
                "Connection: close\r\n\r\n";
            const std::vector<std::uint8_t> bytes(response.begin(), response.end());
            SendAll(bytes);
            m_open = false;
            return false;
        }

        const std::string acceptValue = ComputeAcceptValue(clientKey);
        const std::string response =
            "HTTP/1.1 101 Switching Protocols\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            "Sec-WebSocket-Accept: " +
            acceptValue + "\r\n\r\n";

        const std::vector<std::uint8_t> bytes(response.begin(), response.end());
        if (!SendAll(bytes))
        {
            m_open = false;
            return false;
        }

        return true;
    }

    bool WebSocketConnection::SendAll(const std::vector<std::uint8_t>& data)
    {
        std::size_t sent = 0;
        while (sent < data.size())
        {
            const int result = send(ToSocket(m_socketHandle),
                                    reinterpret_cast<const char*>(data.data() + sent),
                                    static_cast<int>(data.size() - sent),
                                    0);
            if (result <= 0)
            {
                return false;
            }
            sent += static_cast<std::size_t>(result);
        }
        return true;
    }

    bool WebSocketConnection::SendText(const std::string& text)
    {
        if (!m_open.load())
        {
            return false;
        }

        const std::vector<std::uint8_t> frame = WebSocketFrameCodec::EncodeText(text);
        std::lock_guard<std::mutex> guard(m_sendMutex);
        if (!SendAll(frame))
        {
            m_open = false;
            return false;
        }
        return true;
    }

    void WebSocketConnection::Close()
    {
        if (!m_open.exchange(false))
        {
            return;
        }

        const std::vector<std::uint8_t> frame =
            WebSocketFrameCodec::EncodeClose(1000, std::string("normal closure"));
        std::lock_guard<std::mutex> guard(m_sendMutex);
        SendAll(frame);
    }

    bool WebSocketConnection::PumpMessages(const std::function<void(const std::string&)>& onText)
    {
        std::vector<std::uint8_t> chunk(RECEIVE_CHUNK);
        const int received = recv(ToSocket(m_socketHandle),
                                  reinterpret_cast<char*>(chunk.data()),
                                  RECEIVE_CHUNK,
                                  0);
        if (received <= 0)
        {
            m_open = false;
            return false;
        }

        m_receiveBuffer.insert(m_receiveBuffer.end(),
                               chunk.begin(),
                               chunk.begin() + received);

        // 循环解析，缓冲区里可能堆积多帧
        while (true)
        {
            const WebSocketFrameResult frame =
                WebSocketFrameCodec::Decode(m_receiveBuffer.data(), m_receiveBuffer.size());
            if (!frame.complete)
            {
                break;
            }

            m_receiveBuffer.erase(m_receiveBuffer.begin(),
                                  m_receiveBuffer.begin() +
                                      static_cast<std::ptrdiff_t>(frame.consumed));

            if (frame.opCode == WebSocketOpCode::Close)
            {
                m_open = false;
                return false;
            }

            if (frame.opCode == WebSocketOpCode::Ping)
            {
                const std::vector<std::uint8_t> pong =
                    WebSocketFrameCodec::EncodePong(frame.payload);
                std::lock_guard<std::mutex> guard(m_sendMutex);
                SendAll(pong);
                continue;
            }

            if (frame.opCode == WebSocketOpCode::Pong)
            {
                continue;
            }

            if (frame.opCode == WebSocketOpCode::Text ||
                frame.opCode == WebSocketOpCode::Continuation)
            {
                const std::string text(frame.payload.begin(), frame.payload.end());
                if (onText)
                {
                    onText(text);
                }
            }
        }

        return m_open.load();
    }

    WebSocketServer::WebSocketServer(std::string host,
                                     std::uint16_t port,
                                     std::string accessToken,
                                     std::shared_ptr<ILogger> logger)
        : m_host(std::move(host)),
          m_port(port),
          m_accessToken(std::move(accessToken)),
          m_logger(std::move(logger)),
          m_listenSocket(0),
          m_running(false)
    {
    }

    WebSocketServer::~WebSocketServer()
    {
        Stop();
    }

    bool WebSocketServer::Start(TextHandler onText,
                                ConnectionHandler onOpen,
                                ConnectionHandler onClose)
    {
        if (m_running.load())
        {
            return true;
        }

        m_onText = std::move(onText);
        m_onOpen = std::move(onOpen);
        m_onClose = std::move(onClose);

        WSADATA wsaData{};
        if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0)
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Error, "transport", "WSAStartup failed");
            }
            return false;
        }

        const SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listener == INVALID_SOCKET)
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Error, "transport", "socket creation failed");
            }
            WSACleanup();
            return false;
        }

        const int reuse = 1;
        setsockopt(listener, SOL_SOCKET, SO_REUSEADDR,
                   reinterpret_cast<const char*>(&reuse), sizeof(reuse));

        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(m_port);
        if (inet_pton(AF_INET, m_host.c_str(), &address.sin_addr) != 1)
        {
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        }

        if (bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == SOCKET_ERROR)
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Error, "transport",
                                "bind failed on " + m_host + ":" + std::to_string(m_port));
            }
            closesocket(listener);
            WSACleanup();
            return false;
        }

        if (listen(listener, SOMAXCONN) == SOCKET_ERROR)
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Error, "transport", "listen failed");
            }
            closesocket(listener);
            WSACleanup();
            return false;
        }

        m_listenSocket = static_cast<SocketHandle>(listener);
        m_running = true;
        m_acceptThread = std::thread(&WebSocketServer::AcceptLoop, this);

        if (m_logger)
        {
            m_logger->Write(LogLevel::Info, "transport",
                            "listening on " + m_host + ":" + std::to_string(m_port));
        }
        return true;
    }

    void WebSocketServer::AcceptLoop()
    {
        while (m_running.load())
        {
            sockaddr_in clientAddress{};
            int clientLength = sizeof(clientAddress);
            const SOCKET client = accept(ToSocket(m_listenSocket),
                                         reinterpret_cast<sockaddr*>(&clientAddress),
                                         &clientLength);
            if (client == INVALID_SOCKET)
            {
                if (!m_running.load())
                {
                    break;
                }
                continue;
            }

            char addressBuffer[64] = {0};
            inet_ntop(AF_INET, &clientAddress.sin_addr, addressBuffer, sizeof(addressBuffer));
            const std::string remoteAddress =
                std::string(addressBuffer) + ":" + std::to_string(ntohs(clientAddress.sin_port));

            auto connection = std::make_shared<WebSocketConnection>(
                static_cast<SocketHandle>(client), remoteAddress, m_accessToken);

            if (m_logger)
            {
                m_logger->Write(LogLevel::Info, "transport",
                                "incoming connection from " + remoteAddress);
            }

            std::thread worker(&WebSocketServer::ServeConnection, this, connection);
            {
                std::lock_guard<std::mutex> guard(m_connectionsMutex);
                m_connections.push_back(connection);
                m_workerThreads.push_back(std::move(worker));
            }
        }
    }

    void WebSocketServer::ServeConnection(std::shared_ptr<WebSocketConnection> connection)
    {
        if (!connection->PerformHandshake())
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Warn, "transport",
                                "handshake failed for " + connection->GetRemoteAddress());
            }
            return;
        }

        if (m_logger)
        {
            m_logger->Write(LogLevel::Info, "transport",
                            "handshake completed for " + connection->GetRemoteAddress());
        }

        if (m_onOpen)
        {
            m_onOpen(connection->GetRemoteAddress());
        }

        while (m_running.load() && connection->IsOpen())
        {
            const bool alive = connection->PumpMessages(m_onText);
            if (!alive)
            {
                break;
            }
        }

        connection->Close();
        if (m_onClose)
        {
            m_onClose(connection->GetRemoteAddress());
        }

        if (m_logger)
        {
            m_logger->Write(LogLevel::Info, "transport",
                            "connection closed: " + connection->GetRemoteAddress());
        }
    }

    void WebSocketServer::Stop()
    {
        if (!m_running.exchange(false))
        {
            return;
        }

        CloseListener();

        if (m_acceptThread.joinable())
        {
            m_acceptThread.join();
        }

        {
            std::lock_guard<std::mutex> guard(m_connectionsMutex);
            for (const auto& connection : m_connections)
            {
                connection->Close();
            }
            m_connections.clear();
        }

        for (std::thread& worker : m_workerThreads)
        {
            if (worker.joinable())
            {
                worker.join();
            }
        }
        m_workerThreads.clear();

        WSACleanup();

        if (m_logger)
        {
            m_logger->Write(LogLevel::Info, "transport", "server stopped");
        }
    }

    void WebSocketServer::CloseListener()
    {
        if (m_listenSocket != 0)
        {
            closesocket(ToSocket(m_listenSocket));
            m_listenSocket = 0;
        }
    }

    std::size_t WebSocketServer::Broadcast(const std::string& text)
    {
        std::lock_guard<std::mutex> guard(m_connectionsMutex);
        std::size_t delivered = 0;
        for (const auto& connection : m_connections)
        {
            if (connection->IsOpen() && connection->SendText(text))
            {
                ++delivered;
            }
        }
        return delivered;
    }

    std::size_t WebSocketServer::GetConnectionCount() const
    {
        std::lock_guard<std::mutex> guard(m_connectionsMutex);
        return m_connections.size();
    }
}
