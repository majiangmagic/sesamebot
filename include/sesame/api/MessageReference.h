#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace sesame
{
    struct ContextQuote
    {
        std::int64_t sender = 0;
        std::string text;
    };

    struct ContextForward
    {
        std::size_t total = 0;
        // 保留源记录的位置，展开的数量上限按源记录计算。
        std::vector<std::optional<ContextQuote>> messages;
    };

    struct ReferencedMessage
    {
        ContextQuote quote;
        std::vector<std::string> imageUrls;
    };
}
