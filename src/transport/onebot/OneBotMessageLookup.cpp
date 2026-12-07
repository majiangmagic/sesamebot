#include "sesame/transport/onebot/OneBotMessageLookup.h"

#include <charconv>
#include <utility>
#include <nlohmann/json.hpp>

#include "sesame/transport/onebot/OneBotProtocol.h"

namespace sesame
{
    namespace
    {
        ContextQuote ExtractQuotedMessage(const std::string& dataJson)
        {
            const auto node = nlohmann::json::parse(dataJson, nullptr, false);
            const auto message = node.find("message");
            if (message == node.end())
            {
                return {};
            }
            const auto readSender = [](const nlohmann::json& object) -> std::int64_t {
                const auto id = object.find("user_id");
                if (id == object.end())
                {
                    return 0;
                }
                if (id->is_number_integer())
                {
                    return id->get<std::int64_t>();
                }
                if (id->is_string())
                {
                    const auto& number = id->get_ref<const std::string&>();
                    std::int64_t parsed = 0;
                    const auto result = std::from_chars(number.data(), number.data() + number.size(), parsed);
                    if (result.ec == std::errc() && result.ptr == number.data() + number.size())
                    {
                        return parsed;
                    }
                }
                return 0;
            };

            const auto sender = node.find("sender");
            ContextQuote quoted;
            if (sender != node.end())
            {
                quoted.sender = readSender(*sender);
            }
            if (quoted.sender == 0)
            {
                quoted.sender = readSender(node);
            }
            if (message->is_array())
            {
                quoted.text = OneBotProtocol::ParseEventFromMessageArray(message->dump()).GetRichText();
            }
            else if (message->is_string())
            {
                quoted.text = OneBotProtocol::EscapeContextText(message->get<std::string>());
            }
            return quoted;
        }

        std::vector<std::string> ExtractImageUrlsFromMessageData(const std::string& dataJson)
        {
            std::vector<std::string> urls;

            if (dataJson.empty())
            {
                return urls;
            }

            try
            {
                const nlohmann::json root = nlohmann::json::parse(dataJson);
                const auto messageIterator = root.find("message");
                if (messageIterator == root.end() || !messageIterator->is_array())
                {
                    return urls;
                }

                for (const auto& segment : *messageIterator)
                {
                    if (!segment.is_object())
                    {
                        continue;
                    }
                    if (segment.value("type", std::string()) != "image")
                    {
                        continue;
                    }

                    const auto dataIterator = segment.find("data");
                    if (dataIterator == segment.end() || !dataIterator->is_object())
                    {
                        continue;
                    }

                    std::string url = dataIterator->value("url", std::string());
                    if (url.empty())
                    {
                        url = dataIterator->value("file", std::string());
                    }
                    if (url.empty())
                    {
                        continue;
                    }

                    urls.push_back(url);
                }
            }
            catch (...)
            {
                // 解析失败按"没有图片"处理，不影响正常回复
            }

            return urls;
        }
    }

    OneBotMessageLookup::OneBotMessageLookup(IOneBotTransport& transport, std::shared_ptr<ILogger> logger)
        : m_transport(transport), m_logger(std::move(logger))
    {
    }

    ReferencedMessage OneBotMessageLookup::FetchMessage(std::int64_t messageId)
    {
        const nlohmann::json params = {{"message_id", messageId}};
        const auto result = m_transport.CallAction(ActionRequest("get_msg", params.dump()));
        if (!result.IsSucceeded())
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Debug, "bot",
                    "get_msg(" + std::to_string(messageId) + ") failed: retcode=" +
                    std::to_string(result.GetStatusCode()));
            }
            return {};
        }
        const auto& data = result.GetData();
        return {ExtractQuotedMessage(data), ExtractImageUrlsFromMessageData(data)};
    }

    std::optional<ContextForward> OneBotMessageLookup::FetchForward(const std::string& id,
                                                                    std::size_t maxEntries)
    {
        auto data = m_recentForwards.Fetch(id);
        if (data.empty())
        {
            const nlohmann::json params = {{"id", id}};
            const auto result = m_transport.CallAction(ActionRequest("get_forward_msg", params.dump()));
            if (!result.IsSucceeded())
            {
                return std::nullopt;
            }
            data = result.GetData();
            if (data.size() <= 256 * 1024)
            {
                m_recentForwards.Remember(id, data);
            }
        }
        return OneBotProtocol::ParseForwardMessages(data, maxEntries);
    }
}
