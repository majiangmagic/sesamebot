#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>

namespace sesame
{
    struct ContextQuote
    {
        std::int64_t sender = 0;
        std::string text;
    };

    // Resolve message references once per event, including those in stored history.
    class MessageContext
    {
    public:
        using FetchQuote = std::function<ContextQuote(std::int64_t)>;
        using FetchForward = std::function<std::string(const std::string&)>;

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
        std::map<std::string, std::string> m_forwards;
    };
}
