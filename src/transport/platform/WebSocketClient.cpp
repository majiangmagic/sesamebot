#include "sesame/transport/platform/WebSocketClient.h"

#include <random>
#include <string>

#include <winsock2.h>
#include <ws2tcpip.h>

#include "sesame/transport/platform/Sha1Base64.h"
#include "sesame/transport/platform/WebSocketFrame.h"

namespace sesame
{
    namespace
    {
        // 单次接收缓冲区大小
        constexpr int RECEIVE_CHUNK = 8192;

        // 把句柄转成系统套接字类型
        SOCKET ToClientSocket(ClientSocketHandle handle)
        {
            return static_cast<SOCKET>(handle);
        }
    }

    WebSocketClient::WebSocketClient(std::string host,
                                     std::uint16_t port,
                                     std::string path,
                                     std::string accessToken,
                                     std::shared_ptr<ILogger> logger)
        : m_host(std::move(host)),
          m_port(port),
          m_path(path.empty() ? "/" : std::move(path)),
          m_accessToken(std::move(accessToken)),
          m_logger(std::move(logger)),
          m_socketHandle(0),
          m_open(false)
    {
    }

    WebSocketClient::~WebSocketClient()
    {
        Close();
    }

    const std::string& WebSocketClient::GetRemoteDescription() const
    {
        return m_remoteDescription;
    }

    bool WebSocketClient::IsOpen() const
    {
        return m_open.load();
    }

    std::string WebSocketClient::MakeClientKey()
    {
        static thread_local std::mt19937 engine{std::random_device{}()};
        std::uniform_int_distribution<int> distribution(0, 255);

        std::vector<std::uint8_t> bytes(16);
        for (std::uint8_t& value : bytes)
        {
            value = static_cast<std::uint8_t>(distribution(engine));
        }
        return Base64Codec::Encode(bytes);
    }

    bool WebSocketClient::Connect()
    {
        if (m_socketHandle != 0)
        {
            Close();
        }

        WSADATA wsaData{};
        if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0)
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Error, "transport", "WSAStartup failed in client");
            }
            return false;
        }

        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_protocol = IPPROTO_TCP;

        addrinfo* result = nullptr;
        const std::string portText = std::to_string(m_port);
        const int resolved = getaddrinfo(m_host.c_str(), portText.c_str(), &hints, &result);
        if (resolved != 0 || result == nullptr)
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Error, "transport",
                                "cannot resolve " + m_host + ": " + std::to_string(resolved));
            }
            WSACleanup();
            return false;
        }

        const SOCKET client = socket(result->ai_family, result->ai_socktype, result->ai_protocol);
        if (client == INVALID_SOCKET)
        {
            freeaddrinfo(result);
            WSACleanup();
            return false;
        }

        if (connect(client, result->ai_addr, static_cast<int>(result->ai_addrlen)) == SOCKET_ERROR)
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Error, "transport",
                                "connect failed to " + m_host + ":" + portText +
                                    ", code=" + std::to_string(WSAGetLastError()));
            }
            closesocket(client);
            freeaddrinfo(result);
            WSACleanup();
            return false;
        }

        freeaddrinfo(result);

        m_socketHandle = static_cast<ClientSocketHandle>(client);
        m_remoteDescription = m_host + ":" + portText;

        if (!PerformHandshake())
        {
            Close();
            return false;
        }

        m_open = true;
        if (m_logger)
        {
            m_logger->Write(LogLevel::Info, "transport",
                            "connected to " + m_remoteDescription + " as websocket client");
        }
        return true;
    }

    bool WebSocketClient::PerformHandshake()
    {
        const std::string clientKey = MakeClientKey();

        std::string request;
        request += "GET " + m_path + " HTTP/1.1\r\n";
        request += "Host: " + m_host + ":" + std::to_string(m_port) + "\r\n";
        request += "Upgrade: websocket\r\n";
        request += "Connection: Upgrade\r\n";
        request += "Sec-WebSocket-Key: " + clientKey + "\r\n";
        request += "Sec-WebSocket-Version: 13\r\n";
        if (!m_accessToken.empty())
        {
            request += "Authorization: Bearer " + m_accessToken + "\r\n";
        }
        request += "\r\n";

        const std::vector<std::uint8_t> bytes(request.begin(), request.end());
        if (!SendAll(bytes))
        {
            return false;
        }

        std::string header;
        if (!ReadHttpHeader(header))
        {
            return false;
        }

        // 只接受 101 升级成功的响应
        if (header.rfind("HTTP/1.1 101", 0) != 0 && header.rfind("HTTP/1.0 101", 0) != 0)
        {
            if (m_logger)
            {
                const std::size_t end = header.find("\r\n");
                const std::string statusLine =
                    (end == std::string::npos) ? header : header.substr(0, end);
                m_logger->Write(LogLevel::Error, "transport",
                                "handshake rejected by peer: " + statusLine);
            }
            return false;
        }

        return true;
    }

    bool WebSocketClient::ReadHttpHeader(std::string& header)
    {
        const std::string terminator = "\r\n\r\n";
        std::vector<std::uint8_t> buffer;
        buffer.reserve(2048);

        while (buffer.size() < 16384)
        {
            const std::string current(buffer.begin(), buffer.end());
            if (current.find(terminator) != std::string::npos)
            {
                header = current;
                return true;
            }

            std::vector<std::uint8_t> chunk(RECEIVE_CHUNK);
            const int received = recv(ToClientSocket(m_socketHandle),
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

    bool WebSocketClient::SendAll(const std::vector<std::uint8_t>& data)
    {
        std::size_t sent = 0;
        while (sent < data.size())
        {
            const int result = send(ToClientSocket(m_socketHandle),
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

    bool WebSocketClient::SendText(const std::string& text)
    {
        if (!m_open.load())
        {
            return false;
        }

        const std::vector<std::uint8_t> frame = WebSocketFrameCodec::EncodeTextMasked(text);
        std::lock_guard<std::mutex> guard(m_sendMutex);
        if (!SendAll(frame))
        {
            m_open = false;
            return false;
        }
        return true;
    }

    bool WebSocketClient::PumpMessages(const std::function<void(const std::string&)>& onText)
    {
        std::vector<std::uint8_t> chunk(RECEIVE_CHUNK);
        const int received = recv(ToClientSocket(m_socketHandle),
                                  reinterpret_cast<char*>(chunk.data()),
                                  RECEIVE_CHUNK,
                                  0);
        if (received <= 0)
        {
            m_open = false;
            return false;
        }

        m_receiveBuffer.insert(m_receiveBuffer.end(), chunk.begin(), chunk.begin() + received);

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
                // 客户端回 pong 也必须带掩码
                const std::vector<std::uint8_t> pong =
                    WebSocketFrameCodec::EncodePongMasked(frame.payload);
                std::lock_guard<std::mutex> guard(m_sendMutex);
                SendAll(pong);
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

    void WebSocketClient::Close()
    {
        if (m_socketHandle == 0)
        {
            return;
        }

        if (m_open.exchange(false))
        {
            const std::vector<std::uint8_t> frame =
                WebSocketFrameCodec::EncodeCloseMasked(1000, std::string("normal closure"));
            std::lock_guard<std::mutex> guard(m_sendMutex);
            SendAll(frame);
        }

        closesocket(ToClientSocket(m_socketHandle));
        m_socketHandle = 0;
        m_receiveBuffer.clear();
        WSACleanup();
    }
}
