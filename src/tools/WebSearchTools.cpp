// 框架内置的联网能力：搜索与读链接。
//
// 做法：对模型暴露的是普通 function 工具（web_search / read_url），
// 工具内部另发一次子请求，子请求的 tools 里只声明 DeepSeek 服务端工具
// （deepseek_web_search / deepseek_read_url），由 DeepSeek 自己联网完成。
//
// 这样两端都稳：
//   1. 模型一定看得到这个工具（普通 function 定义随主请求下发）
//   2. 服务端搜索一定被触发（子请求里没有别的工具可抢）
// 计费：按官方现行规则，模型调用时触发的服务端搜索不再单独收费，只计 token。

#include "sesame/tools/WebSearchTools.h"

#include <algorithm>
#include <string>

#include <nlohmann/json.hpp>

namespace sesame
{
    namespace
    {
        // 对话补全端点
        const char* CHAT_PATH = "/chat/completions";

        // 子请求的输出上限，够写一份带来源的摘要
        const int SEARCH_MAX_TOKENS = 1200;

        // 读链接的输出上限
        const int READ_MAX_TOKENS = 1600;

        // 子请求返回文本的落地上限，避免撑爆主上下文
        const std::size_t REPLY_LIMIT = 6000;

        // 截断过长文本
        std::string Truncate(const std::string& text, std::size_t limit)
        {
            if (text.size() <= limit)
            {
                return text;
            }
            return text.substr(0, limit) + "...[truncated]";
        }

        // 请求头：JSON 正文加 bearer 鉴权
        std::string BuildHeaders(const std::string& apiKey)
        {
            return "Content-Type: application/json\r\nAuthorization: Bearer " + apiKey + "\r\n";
        }

        // 服务端工具声明：联网搜索
        nlohmann::json SearchServerTools()
        {
            nlohmann::json tools = nlohmann::json::array();
            nlohmann::json item;
            item["type"] = "deepseek_web_search";
            item["name"] = "deepseek_web_search";
            tools.push_back(item);
            return tools;
        }

        // 服务端工具声明：读链接
        nlohmann::json ReadServerTools()
        {
            nlohmann::json tools = nlohmann::json::array();
            nlohmann::json item;
            item["type"] = "deepseek_read_url";
            item["name"] = "deepseek_read_url";
            tools.push_back(item);
            return tools;
        }

        // 从子请求响应里取正文与引用链接
        bool ExtractReply(const std::string& body, std::string& reply, std::string& failure)
        {
            nlohmann::json payload;
            try
            {
                payload = nlohmann::json::parse(body);
            }
            catch (const std::exception& error)
            {
                failure = std::string("invalid response json: ") + error.what();
                return false;
            }

            if (payload.contains("error"))
            {
                const auto& errorNode = payload["error"];
                failure = errorNode.is_object() ? errorNode.value("message", errorNode.dump())
                                                : errorNode.dump();
                return false;
            }

            const auto choices = payload.find("choices");
            if (choices == payload.end() || !choices->is_array() || choices->empty())
            {
                failure = "response has no choices";
                return false;
            }

            const auto& first = (*choices)[0];
            const nlohmann::json message =
                first.contains("message") ? first["message"] : nlohmann::json::object();
            reply = message.value("content", std::string());
            if (reply.empty())
            {
                failure = "model returned an empty answer";
                return false;
            }

            // 把引用来源单列一节，模型据此引用
            if (message.contains("annotations") && message["annotations"].is_array())
            {
                std::string sources;
                int index = 0;
                for (const auto& item : message["annotations"])
                {
                    if (!item.contains("url_citation"))
                    {
                        continue;
                    }
                    const auto& citation = item["url_citation"];
                    const std::string url = citation.value("url", std::string());
                    if (url.empty())
                    {
                        continue;
                    }
                    ++index;
                    sources += std::to_string(index) + ". " + url;
                    const std::string title = citation.value("title", std::string());
                    if (!title.empty())
                    {
                        sources += " | " + title;
                    }
                    sources += "\n";
                }
                if (!sources.empty())
                {
                    reply += "\n\nsources:\n" + sources;
                }
            }

            reply = Truncate(reply, REPLY_LIMIT);
            return true;
        }
    }

    WebSearchTool::WebSearchTool(IHttpClient& http, std::string apiKey, std::string baseUrl,
                                 std::string model, std::shared_ptr<ILogger> logger)
        : m_http(http),
          m_apiKey(std::move(apiKey)),
          m_baseUrl(std::move(baseUrl)),
          m_model(std::move(model)),
          m_logger(std::move(logger))
    {
        m_name = "web_search";
        m_description =
            "Search the live web and get an answer with sources.\n"
            "Use it when the question needs facts you cannot know from memory: 今天/最近的新闻、\n"
            "刚发生的事、实时数据与价格、别人新发布的东西。\n"
            "Do not use it for chit-chat, opinions, or things you already know well.\n"
            "Call read_url afterwards when you need the full text of one specific link.\n"
            "The result is a summary with a sources list; quote what you actually read,\n"
            "never invent links.\n"
            "Args:\n"
            "    query(string): what to look up, natural language, 1-200 characters\n"
            "    focus(string): optional angle, e.g. 只要国内 / 要官方数据 / 近三天";
        m_parametersJson =
            R"({"type":"object","properties":{"query":{"type":"string","description":"What to look up, natural language"},"focus":{"type":"string","description":"Optional angle or constraint, e.g. 只要国内 / 要官方数据 / 近三天"}},"required":["query"]})";
    }

    const std::string& WebSearchTool::GetName() const
    {
        return m_name;
    }

    const std::string& WebSearchTool::GetDescription() const
    {
        return m_description;
    }

    const std::string& WebSearchTool::GetParametersJson() const
    {
        return m_parametersJson;
    }

    bool WebSearchTool::IsParallelSafe() const
    {
        return true;
    }

    ToolResult WebSearchTool::Execute(const ToolContext& context,
                                      const std::string& argumentsJson)
    {
        (void)context;

        if (m_apiKey.empty())
        {
            return ToolResult::Failure("web_search unavailable: api key is not configured");
        }

        std::string query;
        std::string focus;
        try
        {
            const nlohmann::json arguments =
                nlohmann::json::parse(argumentsJson.empty() ? "{}" : argumentsJson);
            query = arguments.value("query", std::string());
            focus = arguments.value("focus", std::string());
        }
        catch (...)
        {
            return ToolResult::Failure("arguments must be a json object");
        }

        // 去掉首尾空白，空查询直接拒绝
        const std::size_t first = query.find_first_not_of(" \t\r\n");
        if (first == std::string::npos)
        {
            return ToolResult::Failure("query must not be blank");
        }
        const std::size_t last = query.find_last_not_of(" \t\r\n");
        query = query.substr(first, last - first + 1);
        if (query.size() > 200)
        {
            query = query.substr(0, 200);
        }

        std::string instruction = "联网搜索并回答：" + query;
        if (!focus.empty())
        {
            instruction += "；侧重：" + focus;
        }
        instruction +=
            "。要求：给出事实结论，标注出处链接与日期；只写搜索结果本身，不要寒暄，"
            "不要说明你在用什么工具。";

        nlohmann::json body;
        body["model"] = m_model;
        body["messages"] = nlohmann::json::array();
        body["messages"].push_back({{"role", "user"}, {"content", instruction}});
        body["tools"] = SearchServerTools();
        body["max_tokens"] = SEARCH_MAX_TOKENS;

        const HttpResponse response =
            m_http.PostJson(m_baseUrl + CHAT_PATH, body.dump(), BuildHeaders(m_apiKey));

        if (!response.succeeded)
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Warn, "web_search",
                                "request failed: " + response.failureReason);
            }
            return ToolResult::Failure(
                "web search failed: " + response.failureReason +
                (response.body.empty() ? std::string()
                                       : " | " + Truncate(response.body, 300)));
        }

        std::string reply;
        std::string failure;
        if (!ExtractReply(response.body, reply, failure))
        {
            return ToolResult::Failure("web search failed: " + failure);
        }

        if (m_logger)
        {
            m_logger->Write(LogLevel::Info, "web_search",
                            "query=" + query + " replyBytes=" + std::to_string(reply.size()));
        }
        return ToolResult::Success(reply);
    }

    ReadUrlTool::ReadUrlTool(IHttpClient& http, std::string apiKey, std::string baseUrl,
                             std::string model, std::shared_ptr<ILogger> logger)
        : m_http(http),
          m_apiKey(std::move(apiKey)),
          m_baseUrl(std::move(baseUrl)),
          m_model(std::move(model)),
          m_logger(std::move(logger))
    {
        m_name = "read_url";
        m_description =
            "Open one http(s) link and get its title and content in your context.\n"
            "Use it when someone posts a link and the answer depends on what is actually on the\n"
            "page, or after web_search when you need one result in full.\n"
            "Do not guess page contents from the URL alone.\n"
            "Args:\n"
            "    url(string): the http or https link to read";
        m_parametersJson =
            R"({"type":"object","properties":{"url":{"type":"string","description":"The http or https link to read"}},"required":["url"]})";
    }

    const std::string& ReadUrlTool::GetName() const
    {
        return m_name;
    }

    const std::string& ReadUrlTool::GetDescription() const
    {
        return m_description;
    }

    const std::string& ReadUrlTool::GetParametersJson() const
    {
        return m_parametersJson;
    }

    bool ReadUrlTool::IsParallelSafe() const
    {
        return true;
    }

    ToolResult ReadUrlTool::Execute(const ToolContext& context,
                                    const std::string& argumentsJson)
    {
        (void)context;

        if (m_apiKey.empty())
        {
            return ToolResult::Failure("read_url unavailable: api key is not configured");
        }

        std::string url;
        try
        {
            const nlohmann::json arguments =
                nlohmann::json::parse(argumentsJson.empty() ? "{}" : argumentsJson);
            url = arguments.value("url", std::string());
        }
        catch (...)
        {
            return ToolResult::Failure("arguments must be a json object");
        }

        // 只收 http(s)，避免被拿来读本地文件
        const bool httpScheme =
            url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0;
        if (!httpScheme || url.size() > 8192)
        {
            return ToolResult::Failure("url must be an http or https link");
        }

        nlohmann::json body;
        body["model"] = m_model;
        body["messages"] = nlohmann::json::array();
        body["messages"].push_back(
            {{"role", "user"},
             {"content", "读一下这个链接并总结要点：" + url +
                             "。给出标题、发布日期与要点；不要寒暄，不要说明你用了什么工具。"}});
        body["tools"] = ReadServerTools();
        body["max_tokens"] = READ_MAX_TOKENS;

        const HttpResponse response =
            m_http.PostJson(m_baseUrl + CHAT_PATH, body.dump(), BuildHeaders(m_apiKey));

        if (!response.succeeded)
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Warn, "read_url",
                                "request failed: " + response.failureReason);
            }
            return ToolResult::Failure(
                "read url failed: " + response.failureReason +
                (response.body.empty() ? std::string()
                                       : " | " + Truncate(response.body, 300)));
        }

        std::string reply;
        std::string failure;
        if (!ExtractReply(response.body, reply, failure))
        {
            return ToolResult::Failure("read url failed: " + failure);
        }

        if (m_logger)
        {
            m_logger->Write(LogLevel::Info, "read_url",
                            "url=" + url + " replyBytes=" + std::to_string(reply.size()));
        }
        return ToolResult::Success(reply);
    }
}
