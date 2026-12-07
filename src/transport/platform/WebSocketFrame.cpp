#include "sesame/transport/platform/WebSocketFrame.h"

#include <random>

namespace sesame
{
    namespace
    {
        // 生成客户端掩码键，使用线程局部随机引擎避免锁竞争
        void FillMaskKey(std::uint8_t (&key)[4])
        {
            static thread_local std::mt19937 engine{std::random_device{}()};
            std::uniform_int_distribution<int> distribution(0, 255);
            for (int index = 0; index < 4; ++index)
            {
                key[index] = static_cast<std::uint8_t>(distribution(engine));
            }
        }
    }
    WebSocketFrameResult WebSocketFrameCodec::Decode(const std::uint8_t* data,
                                                     std::size_t length)
    {
        WebSocketFrameResult result;

        // 基础头部至少需要 2 字节
        if (data == nullptr || length < 2)
        {
            return result;
        }

        const std::uint8_t firstByte = data[0];
        const std::uint8_t secondByte = data[1];

        result.finalFragment = (firstByte & 0x80) != 0;
        result.opCode = static_cast<WebSocketOpCode>(firstByte & 0x0F);

        const bool masked = (secondByte & 0x80) != 0;
        std::uint64_t payloadLength = static_cast<std::uint64_t>(secondByte & 0x7F);

        std::size_t offset = 2;

        // 扩展长度：126 表示 16 位，127 表示 64 位
        if (payloadLength == 126)
        {
            if (length < offset + 2)
            {
                return result;
            }
            payloadLength = (static_cast<std::uint64_t>(data[offset]) << 8) |
                            static_cast<std::uint64_t>(data[offset + 1]);
            offset += 2;
        }
        else if (payloadLength == 127)
        {
            if (length < offset + 8)
            {
                return result;
            }
            payloadLength = 0;
            for (std::size_t index = 0; index < 8; ++index)
            {
                payloadLength = (payloadLength << 8) | static_cast<std::uint64_t>(data[offset + index]);
            }
            offset += 8;
        }

        // 客户端帧必须带 4 字节掩码键
        std::uint8_t maskKey[4] = {0, 0, 0, 0};
        if (masked)
        {
            if (length < offset + 4)
            {
                return result;
            }
            maskKey[0] = data[offset];
            maskKey[1] = data[offset + 1];
            maskKey[2] = data[offset + 2];
            maskKey[3] = data[offset + 3];
            offset += 4;
        }

        // 数据区不足时说明还是半包
        const std::uint64_t totalNeeded = static_cast<std::uint64_t>(offset) + payloadLength;
        if (static_cast<std::uint64_t>(length) < totalNeeded)
        {
            return result;
        }

        result.payload.resize(static_cast<std::size_t>(payloadLength));
        for (std::uint64_t index = 0; index < payloadLength; ++index)
        {
            const std::uint8_t raw = data[offset + static_cast<std::size_t>(index)];
            result.payload[static_cast<std::size_t>(index)] =
                masked ? static_cast<std::uint8_t>(raw ^ maskKey[index % 4]) : raw;
        }

        result.complete = true;
        result.consumed = static_cast<std::size_t>(totalNeeded);
        return result;
    }

    std::vector<std::uint8_t> WebSocketFrameCodec::EncodeFrame(
        WebSocketOpCode opCode,
        const std::vector<std::uint8_t>& payload)
    {
        std::vector<std::uint8_t> frame;
        frame.reserve(payload.size() + 10);

        // 服务端发送的帧不再分片，且不设置掩码位
        frame.push_back(static_cast<std::uint8_t>(0x80 | static_cast<std::uint8_t>(opCode)));

        const std::uint64_t size = static_cast<std::uint64_t>(payload.size());
        if (size < 126)
        {
            frame.push_back(static_cast<std::uint8_t>(size));
        }
        else if (size <= 0xFFFF)
        {
            frame.push_back(126);
            frame.push_back(static_cast<std::uint8_t>((size >> 8) & 0xFF));
            frame.push_back(static_cast<std::uint8_t>(size & 0xFF));
        }
        else
        {
            frame.push_back(127);
            for (int shift = 56; shift >= 0; shift -= 8)
            {
                frame.push_back(static_cast<std::uint8_t>((size >> shift) & 0xFF));
            }
        }

        frame.insert(frame.end(), payload.begin(), payload.end());
        return frame;
    }

    std::vector<std::uint8_t> WebSocketFrameCodec::EncodeText(const std::string& text)
    {
        const std::vector<std::uint8_t> payload(text.begin(), text.end());
        return EncodeFrame(WebSocketOpCode::Text, payload);
    }

    std::vector<std::uint8_t> WebSocketFrameCodec::EncodeFrameMasked(
        WebSocketOpCode opCode,
        const std::vector<std::uint8_t>& payload)
    {
        std::vector<std::uint8_t> frame;
        frame.reserve(payload.size() + 14);

        frame.push_back(static_cast<std::uint8_t>(0x80 | static_cast<std::uint8_t>(opCode)));

        const std::uint64_t size = static_cast<std::uint64_t>(payload.size());
        if (size < 126)
        {
            frame.push_back(static_cast<std::uint8_t>(0x80 | size));
        }
        else if (size <= 0xFFFF)
        {
            frame.push_back(static_cast<std::uint8_t>(0x80 | 126));
            frame.push_back(static_cast<std::uint8_t>((size >> 8) & 0xFF));
            frame.push_back(static_cast<std::uint8_t>(size & 0xFF));
        }
        else
        {
            frame.push_back(static_cast<std::uint8_t>(0x80 | 127));
            for (int shift = 56; shift >= 0; shift -= 8)
            {
                frame.push_back(static_cast<std::uint8_t>((size >> shift) & 0xFF));
            }
        }

        std::uint8_t maskKey[4] = {0, 0, 0, 0};
        FillMaskKey(maskKey);
        frame.push_back(maskKey[0]);
        frame.push_back(maskKey[1]);
        frame.push_back(maskKey[2]);
        frame.push_back(maskKey[3]);

        for (std::size_t index = 0; index < payload.size(); ++index)
        {
            frame.push_back(static_cast<std::uint8_t>(payload[index] ^ maskKey[index % 4]));
        }

        return frame;
    }

    std::vector<std::uint8_t> WebSocketFrameCodec::EncodeTextMasked(const std::string& text)
    {
        const std::vector<std::uint8_t> payload(text.begin(), text.end());
        return EncodeFrameMasked(WebSocketOpCode::Text, payload);
    }

    std::vector<std::uint8_t> WebSocketFrameCodec::EncodeCloseMasked(std::uint16_t statusCode,
                                                                    const std::string& reason)
    {
        std::vector<std::uint8_t> payload;
        payload.push_back(static_cast<std::uint8_t>((statusCode >> 8) & 0xFF));
        payload.push_back(static_cast<std::uint8_t>(statusCode & 0xFF));
        payload.insert(payload.end(), reason.begin(), reason.end());
        return EncodeFrameMasked(WebSocketOpCode::Close, payload);
    }

    std::vector<std::uint8_t> WebSocketFrameCodec::EncodePong(
        const std::vector<std::uint8_t>& payload)
    {
        return EncodeFrame(WebSocketOpCode::Pong, payload);
    }

    std::vector<std::uint8_t> WebSocketFrameCodec::EncodePongMasked(
        const std::vector<std::uint8_t>& payload)
    {
        return EncodeFrameMasked(WebSocketOpCode::Pong, payload);
    }

    std::vector<std::uint8_t> WebSocketFrameCodec::EncodeClose(std::uint16_t statusCode,
                                                               const std::string& reason)
    {
        std::vector<std::uint8_t> payload;
        payload.push_back(static_cast<std::uint8_t>((statusCode >> 8) & 0xFF));
        payload.push_back(static_cast<std::uint8_t>(statusCode & 0xFF));
        payload.insert(payload.end(), reason.begin(), reason.end());
        return EncodeFrame(WebSocketOpCode::Close, payload);
    }
}
