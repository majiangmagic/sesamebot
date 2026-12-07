#include "sesame/transport/platform/Sha1Base64.h"

#include <array>
#include <cstring>

namespace sesame
{
    namespace
    {
        // 左循环移位
        inline std::uint32_t RotateLeft(std::uint32_t value, std::uint32_t bits)
        {
            return (value << bits) | (value >> (32 - bits));
        }

        // Base64 编码表
        const char ENCODE_TABLE[] =
            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

        // 把 Base64 字符转换为数值，非法字符返回 -1
        inline int DecodeChar(char character)
        {
            if (character >= 'A' && character <= 'Z')
            {
                return character - 'A';
            }
            if (character >= 'a' && character <= 'z')
            {
                return character - 'a' + 26;
            }
            if (character >= '0' && character <= '9')
            {
                return character - '0' + 52;
            }
            if (character == '+')
            {
                return 62;
            }
            if (character == '/')
            {
                return 63;
            }
            return -1;
        }
    }

    std::vector<std::uint8_t> Sha1Digest::Compute(const std::string& input)
    {
        const std::vector<std::uint8_t> bytes(input.begin(), input.end());
        return Compute(bytes);
    }

    std::vector<std::uint8_t> Sha1Digest::Compute(const std::vector<std::uint8_t>& input)
    {
        std::vector<std::uint8_t> message = input;

        // 追加 0x80 作为填充起始
        message.push_back(0x80);

        // 填充至长度除以 56 余 56，留出 8 字节长度字段
        while (message.size() % 64 != 56)
        {
            message.push_back(0x00);
        }

        // 追加原始比特长度，大端 64 位
        const std::uint64_t bitLength =
            static_cast<std::uint64_t>(input.size()) * static_cast<std::uint64_t>(8);
        for (int shift = 56; shift >= 0; shift -= 8)
        {
            message.push_back(static_cast<std::uint8_t>((bitLength >> shift) & 0xFF));
        }

        std::uint32_t h0 = 0x67452301;
        std::uint32_t h1 = 0xEFCDAB89;
        std::uint32_t h2 = 0x98BADCFE;
        std::uint32_t h3 = 0x10325476;
        std::uint32_t h4 = 0xC3D2E1F0;

        // 按 64 字节分块处理
        for (std::size_t offset = 0; offset < message.size(); offset += 64)
        {
            std::array<std::uint32_t, 80> words{};

            // 组装前 16 个字，大端解释
            for (std::size_t index = 0; index < 16; ++index)
            {
                const std::size_t base = offset + index * 4;
                words[index] = (static_cast<std::uint32_t>(message[base]) << 24) |
                               (static_cast<std::uint32_t>(message[base + 1]) << 16) |
                               (static_cast<std::uint32_t>(message[base + 2]) << 8) |
                               (static_cast<std::uint32_t>(message[base + 3]));
            }

            // 扩展剩余 64 个字
            for (std::size_t index = 16; index < 80; ++index)
            {
                words[index] = RotateLeft(words[index - 3] ^ words[index - 8] ^
                                              words[index - 14] ^ words[index - 16],
                                          1);
            }

            std::uint32_t a = h0;
            std::uint32_t b = h1;
            std::uint32_t c = h2;
            std::uint32_t d = h3;
            std::uint32_t e = h4;

            // 80 轮主循环
            for (std::size_t index = 0; index < 80; ++index)
            {
                std::uint32_t f = 0;
                std::uint32_t k = 0;

                if (index < 20)
                {
                    f = (b & c) | ((~b) & d);
                    k = 0x5A827999;
                }
                else if (index < 40)
                {
                    f = b ^ c ^ d;
                    k = 0x6ED9EBA1;
                }
                else if (index < 60)
                {
                    f = (b & c) | (b & d) | (c & d);
                    k = 0x8F1BBCDC;
                }
                else
                {
                    f = b ^ c ^ d;
                    k = 0xCA62C1D6;
                }

                const std::uint32_t temp =
                    RotateLeft(a, 5) + f + e + k + words[index];
                e = d;
                d = c;
                c = RotateLeft(b, 30);
                b = a;
                a = temp;
            }

            h0 += a;
            h1 += b;
            h2 += c;
            h3 += d;
            h4 += e;
        }

        std::vector<std::uint8_t> digest;
        digest.reserve(20);
        const std::array<std::uint32_t, 5> state{h0, h1, h2, h3, h4};
        for (const std::uint32_t word : state)
        {
            digest.push_back(static_cast<std::uint8_t>((word >> 24) & 0xFF));
            digest.push_back(static_cast<std::uint8_t>((word >> 16) & 0xFF));
            digest.push_back(static_cast<std::uint8_t>((word >> 8) & 0xFF));
            digest.push_back(static_cast<std::uint8_t>(word & 0xFF));
        }
        return digest;
    }

    std::string Base64Codec::Encode(const std::string& input)
    {
        const std::vector<std::uint8_t> bytes(input.begin(), input.end());
        return Encode(bytes);
    }

    std::string Base64Codec::Encode(const std::vector<std::uint8_t>& input)
    {
        std::string output;
        output.reserve((input.size() + 2) / 3 * 4);

        std::size_t index = 0;
        while (index + 2 < input.size())
        {
            const std::uint32_t triple =
                (static_cast<std::uint32_t>(input[index]) << 16) |
                (static_cast<std::uint32_t>(input[index + 1]) << 8) |
                (static_cast<std::uint32_t>(input[index + 2]));

            output.push_back(ENCODE_TABLE[(triple >> 18) & 0x3F]);
            output.push_back(ENCODE_TABLE[(triple >> 12) & 0x3F]);
            output.push_back(ENCODE_TABLE[(triple >> 6) & 0x3F]);
            output.push_back(ENCODE_TABLE[triple & 0x3F]);
            index += 3;
        }

        const std::size_t remaining = input.size() - index;
        if (remaining == 1)
        {
            const std::uint32_t triple = static_cast<std::uint32_t>(input[index]) << 16;
            output.push_back(ENCODE_TABLE[(triple >> 18) & 0x3F]);
            output.push_back(ENCODE_TABLE[(triple >> 12) & 0x3F]);
            output.push_back('=');
            output.push_back('=');
        }
        else if (remaining == 2)
        {
            const std::uint32_t triple =
                (static_cast<std::uint32_t>(input[index]) << 16) |
                (static_cast<std::uint32_t>(input[index + 1]) << 8);
            output.push_back(ENCODE_TABLE[(triple >> 18) & 0x3F]);
            output.push_back(ENCODE_TABLE[(triple >> 12) & 0x3F]);
            output.push_back(ENCODE_TABLE[(triple >> 6) & 0x3F]);
            output.push_back('=');
        }

        return output;
    }

    std::vector<std::uint8_t> Base64Codec::Decode(const std::string& input)
    {
        std::vector<std::uint8_t> output;
        output.reserve(input.size() / 4 * 3);

        std::uint32_t buffer = 0;
        int bits = 0;
        for (const char character : input)
        {
            if (character == '=')
            {
                break;
            }
            if (character == '\r' || character == '\n' || character == ' ')
            {
                continue;
            }

            const int value = DecodeChar(character);
            if (value < 0)
            {
                return {};
            }

            buffer = (buffer << 6) | static_cast<std::uint32_t>(value);
            bits += 6;
            if (bits >= 8)
            {
                bits -= 8;
                output.push_back(static_cast<std::uint8_t>((buffer >> bits) & 0xFF));
            }
        }

        return output;
    }
}
