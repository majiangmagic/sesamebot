#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>

#include "sesame/api/MessageReference.h"

namespace sesame
{
    // Resolve message references once per event, including those in stored history.
    class MessageContext
    {
    public:
        using FetchQuote = std::function<ContextQuote(std::int64_t)>;
        using FetchForward = std::function<std::optional<ContextForward>(const std::string&, std::size_t)>;

        MessageContext(FetchQuote fetchQuote, FetchForward fetchForward);
        std::string Snapshot(const std::string& text);
        std::string Format(const std::string& text, int quoteDepth = 1);

    private:
        std::string Expand(const std::string& text, int forwardDepth, int quoteDepth,
                           bool omitOuterQuote, bool expandForwards);
        std::string FormatForward(const std::string& id, int depth);

        FetchQuote m_fetchQuote;
        FetchForward m_fetchForward;
        std::map<std::int64_t, ContextQuote> m_quotes;
        std::map<std::string, std::optional<ContextForward>> m_forwards;
    };
}
