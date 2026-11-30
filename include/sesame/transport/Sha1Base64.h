#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace sesame
{
    // SHA-1 摘要计算器，用于 WebSocket 握手校验，避免依赖系统加密库
    class Sha1Digest
    {
    public:
        // 计算给定字节序列的 SHA-1 摘要，返回 20 字节原始值
        static std::vector<std::uint8_t> Compute(const std::vector<std::uint8_t>& input);

        // 计算给定文本的 SHA-1 摘要，返回 20 字节原始值
        static std::vector<std::uint8_t> Compute(const std::string& input);
    };

    // Base64 编解码器，握手与协议字段都需要
    class Base64Codec
    {
    public:
        // 把原始字节编码为 Base64 文本
        static std::string Encode(const std::vector<std::uint8_t>& input);

        // 把文本字节编码为 Base64 文本
        static std::string Encode(const std::string& input);

        // 把 Base64 文本解码为原始字节，输入非法时返回空序列
        static std::vector<std::uint8_t> Decode(const std::string& input);
    };
}
