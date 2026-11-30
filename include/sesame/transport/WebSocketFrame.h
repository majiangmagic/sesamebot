#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace sesame
{
    // WebSocket 帧操作码，仅覆盖本框架需要的类型
    enum class WebSocketOpCode : std::uint8_t
    {
        // 分片续帧
        Continuation = 0x0,
        // 文本帧
        Text = 0x1,
        // 二进制帧
        Binary = 0x2,
        // 关闭帧
        Close = 0x8,
        // 心跳请求
        Ping = 0x9,
        // 心跳应答
        Pong = 0xA
    };

    // 帧解析结果，包含完整性与消耗字节数
    class WebSocketFrameResult
    {
    public:
        // 缓冲区中是否构成一个完整帧
        bool complete = false;
        // 本次解析消耗的字节数，不完整时为 0
        std::size_t consumed = 0;
        // 帧操作码
        WebSocketOpCode opCode = WebSocketOpCode::Continuation;
        // 是否为分片末帧
        bool finalFragment = true;
        // 已解除掩码的应用数据
        std::vector<std::uint8_t> payload;
    };

    // WebSocket 帧编解码器，负责分片、掩码与长度解析
    class WebSocketFrameCodec
    {
    public:
        // 从字节缓冲区解析一个帧，数据不足时标记为不完整
        static WebSocketFrameResult Decode(const std::uint8_t* data, std::size_t length);

        // 编码一个文本帧，服务端发送不加掩码
        static std::vector<std::uint8_t> EncodeText(const std::string& text);

        // 编码一个带掩码的文本帧，客户端发送必须掩码
        static std::vector<std::uint8_t> EncodeTextMasked(const std::string& text);

        // 编码一个带掩码的关闭帧，客户端使用
        static std::vector<std::uint8_t> EncodeCloseMasked(std::uint16_t statusCode,
                                                           const std::string& reason);

        // 编码一个心跳应答帧
        static std::vector<std::uint8_t> EncodePong(const std::vector<std::uint8_t>& payload);

        // 编码一个带掩码的心跳应答帧，客户端使用
        static std::vector<std::uint8_t> EncodePongMasked(
            const std::vector<std::uint8_t>& payload);

        // 编码一个关闭帧，带状态码与原因
        static std::vector<std::uint8_t> EncodeClose(std::uint16_t statusCode,
                                                     const std::string& reason);

    private:
        // 组装带操作码与数据的完整帧，服务端方向不设置掩码位
        static std::vector<std::uint8_t> EncodeFrame(WebSocketOpCode opCode,
                                                     const std::vector<std::uint8_t>& payload);

        // 组装带随机掩码的完整帧，客户端方向使用
        static std::vector<std::uint8_t> EncodeFrameMasked(
            WebSocketOpCode opCode,
            const std::vector<std::uint8_t>& payload);
    };
}
