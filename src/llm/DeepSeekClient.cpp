#include "sesame/llm/DeepSeekClient.h"

#include <cstdlib>
#include <string>

#include <nlohmann/json.hpp>

#include <windows.h>
#include <winhttp.h>

namespace sesame
{
    namespace
    {
        // 把 UTF-8 文本转换为 UTF-16，供 WinHTTP 宽字符接口使用
        std::wstring ToWide(const std::string& text)
        {
            if (text.empty())
            {
                return std::wstring();
            }
            const int length = MultiByteToWideChar(CP_UTF8, 0, text.c_str(),
                                                   static_cast<int>(text.size()), nullptr, 0);
            if (length <= 0)
            {
                return std::wstring();
            }
            std::wstring wide(static_cast<std::size_t>(length), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                wide.data(), length);
            return wide;
        }

        // 把角色枚举映射为接口字段文本
        const char* RoleToText(MessageRole role)
        {
            switch (role)
            {
            case MessageRole::System:
                return "system";
            case MessageRole::User:
                return "user";
            case MessageRole::Assistant:
                return "assistant";
            case MessageRole::Tool:
                return "tool";
            default:
                return "user";
            }
        }

        // 关闭句柄的小工具，保证异常路径也能释放
        void CloseIfValid(HINTERNET handle)
        {
            if (handle != nullptr)
            {
                WinHttpCloseHandle(handle);
            }
        }
    }

    DeepSeekClient::DeepSeekClient(RuntimeConfig config,
                                   std::string apiKey,
                                   std::shared_ptr<ILogger> logger, bool allowRedirects)
        : m_config(std::move(config)), m_apiKey(std::move(apiKey)),
          m_allowRedirects(allowRedirects), m_logger(std::move(logger))
    {
    }

    std::string DeepSeekClient::ResolveApiKey(const std::string& environmentName)
    {
        const char* value = std::getenv(environmentName.c_str());
        if (value == nullptr)
        {
            return std::string();
        }
        return std::string(value);
    }

    const std::string& DeepSeekClient::GetModelName() const
    {
        return m_config.llmModel;
    }

    std::string DeepSeekClient::BuildRequestBody(const std::vector<ChatMessage>& messages,
                                                 const std::vector<ToolDefinition>& tools,
                                                 const LlmOptions& options) const
    {
        nlohmann::json body;
        body["model"] = options.model.empty() ? m_config.llmModel : options.model;
        body["stream"] = false;

        if (options.maxOutputTokens > 0)
        {
            body["max_tokens"] = options.maxOutputTokens;
        }
        if (options.temperature >= 0.0)
        {
            body["temperature"] = options.temperature;
        }

        nlohmann::json messageArray = nlohmann::json::array();
        for (const ChatMessage& message : messages)
        {
            nlohmann::json item;
            item["role"] = RoleToText(message.GetRole());

            // 工具结果消息必须带调用标识，正文放在 content
            if (message.GetRole() == MessageRole::Tool)
            {
                item["content"] = message.GetContent();
                item["tool_call_id"] = message.GetToolCallId();
            }
            else if (message.HasImages())
            {
                // 多模态消息：content 改为 parts 数组，文本与图片交替
                nlohmann::json parts = nlohmann::json::array();
                if (!message.GetContent().empty())
                {
                    nlohmann::json textPart;
                    textPart["type"] = "text";
                    textPart["text"] = message.GetContent();
                    parts.push_back(textPart);
                }
                for (const std::string& url : message.GetImageUrls())
                {
                    nlohmann::json imagePart;
                    imagePart["type"] = "image_url";
                    imagePart["image_url"]["url"] = url;
                    parts.push_back(imagePart);
                }
                item["content"] = parts;
            }
            else if (!message.GetToolCalls().empty())
            {
                // 助手消息携带工具调用时，content 允许为空
                if (!message.GetContent().empty())
                {
                    item["content"] = message.GetContent();
                }
                nlohmann::json callArray = nlohmann::json::array();
                for (const ToolCall& call : message.GetToolCalls())
                {
                    nlohmann::json callItem;
                    callItem["id"] = call.GetId();
                    callItem["type"] = "function";
                    callItem["function"]["name"] = call.GetName();
                    callItem["function"]["arguments"] = call.GetArgumentsJson();
                    callArray.push_back(callItem);
                }
                item["tool_calls"] = callArray;
            }
            else
            {
                item["content"] = message.GetContent();
            }

            messageArray.push_back(item);
        }
        body["messages"] = messageArray;

        // 启用工具调用时下发定义，禁用时不下发任何工具
        // 工具数组：服务端工具在前，本地 function 工具在后（顺序理由见下）
        // 服务端工具由 DeepSeek 自己执行（联网搜索、读链接），我们只声明。
        nlohmann::json toolArray = nlohmann::json::array();

        // 服务端工具必须排在 function 工具之前。
        // DeepSeek 只在数组开头连续识别 type=deepseek_web_search / deepseek_read_url，
        // 一旦前面出现 type=function 条目，后面这两个会被整条丢弃，模型侧表现为
        // “我手里没有联网搜索工具”。实测（deepseek-flash）：
        //   [function..., server...] -> usage.server_tool_use 缺失，模型自称没有搜索工具
        //   [server..., function...] -> usage.server_tool_use.tool_search>0，正常联网
        if (m_config.webSearchEnabled)
        {
            nlohmann::json searchTool;
            searchTool["type"] = "deepseek_web_search";
            searchTool["name"] = "deepseek_web_search";
            toolArray.push_back(searchTool);

            nlohmann::json readUrlTool;
            readUrlTool["type"] = "deepseek_read_url";
            readUrlTool["name"] = "deepseek_read_url";
            toolArray.push_back(readUrlTool);
        }

        if (options.enableTools && !tools.empty())
        {
            for (const ToolDefinition& tool : tools)
            {
                nlohmann::json toolItem;
                toolItem["type"] = "function";
                toolItem["function"]["name"] = tool.GetName();
                toolItem["function"]["description"] = tool.GetDescription();
                try
                {
                    toolItem["function"]["parameters"] =
                        nlohmann::json::parse(tool.GetParametersJson());
                }
                catch (...)
                {
                    toolItem["function"]["parameters"] = nlohmann::json::object();
                }
                toolArray.push_back(toolItem);
            }
        }

        if (!toolArray.empty())
        {
            body["tools"] = toolArray;
        }
        return body.dump(-1, ' ', false);
    }

    ChatResponse DeepSeekClient::ParseResponseBody(const std::string& body)
    {
        ChatResponse response;

        nlohmann::json node;
        try
        {
            node = nlohmann::json::parse(body);
        }
        catch (const std::exception& error)
        {
            response.failureReason = std::string("invalid response json: ") + error.what();
            return response;
        }

        // 服务端错误结构优先处理
        if (node.contains("error") && node["error"].is_object())
        {
            const auto& errorNode = node["error"];
            if (errorNode.contains("message") && errorNode["message"].is_string())
            {
                response.failureReason = errorNode["message"].get<std::string>();
            }
            else
            {
                response.failureReason = "upstream error without message";
            }
            return response;
        }

        const auto choicesIterator = node.find("choices");
        if (choicesIterator == node.end() || !choicesIterator->is_array() ||
            choicesIterator->empty())
        {
            response.failureReason = "response has no choices";
            return response;
        }

        const auto& choice = (*choicesIterator)[0];
        const auto messageIterator = choice.find("message");
        if (messageIterator == choice.end() || !messageIterator->is_object())
        {
            response.failureReason = "response has no message";
            return response;
        }

        const auto& message = *messageIterator;

        const auto contentIterator = message.find("content");
        if (contentIterator != message.end() && contentIterator->is_string())
        {
            response.content = contentIterator->get<std::string>();
        }

        const auto toolCallsIterator = message.find("tool_calls");
        if (toolCallsIterator != message.end() && toolCallsIterator->is_array())
        {
            for (const auto& item : *toolCallsIterator)
            {
                if (!item.is_object())
                {
                    continue;
                }
                const auto functionIterator = item.find("function");
                if (functionIterator == item.end() || !functionIterator->is_object())
                {
                    continue;
                }

                std::string id;
                if (item.contains("id") && item["id"].is_string())
                {
                    id = item["id"].get<std::string>();
                }

                std::string name;
                if (functionIterator->contains("name") &&
                    (*functionIterator)["name"].is_string())
                {
                    name = (*functionIterator)["name"].get<std::string>();
                }

                std::string arguments;
                if (functionIterator->contains("arguments") &&
                    (*functionIterator)["arguments"].is_string())
                {
                    arguments = (*functionIterator)["arguments"].get<std::string>();
                }

                if (!name.empty())
                {
                    response.toolCalls.emplace_back(id, name, arguments);
                }
            }
        }

        const auto usageIterator = node.find("usage");
        if (usageIterator != node.end() && usageIterator->is_object())
        {
            if (usageIterator->contains("prompt_tokens") &&
                (*usageIterator)["prompt_tokens"].is_number_integer())
            {
                response.promptTokens = (*usageIterator)["prompt_tokens"].get<std::int64_t>();
            }
            if (usageIterator->contains("completion_tokens") &&
                (*usageIterator)["completion_tokens"].is_number_integer())
            {
                response.completionTokens =
                    (*usageIterator)["completion_tokens"].get<std::int64_t>();
            }
        }

        response.succeeded = true;
        return response;
    }

    void DeepSeekClient::ParseEndpoint(const std::string& baseUrl,
                                       std::string& host,
                                       unsigned short& port,
                                       bool& secure,
                                       std::string& pathPrefix) const
    {
        std::string working = baseUrl;

        secure = true;
        if (working.rfind("https://", 0) == 0)
        {
            working = working.substr(8);
            secure = true;
        }
        else if (working.rfind("http://", 0) == 0)
        {
            working = working.substr(7);
            secure = false;
        }

        const std::size_t slash = working.find('/');
        std::string hostPart = (slash == std::string::npos) ? working : working.substr(0, slash);
        pathPrefix = (slash == std::string::npos) ? std::string() : working.substr(slash);

        const std::size_t colon = hostPart.find(':');
        if (colon == std::string::npos)
        {
            host = hostPart;
            port = secure ? 443 : 80;
        }
        else
        {
            host = hostPart.substr(0, colon);
            port = static_cast<unsigned short>(std::stoi(hostPart.substr(colon + 1)));
        }

        while (!pathPrefix.empty() && pathPrefix.back() == '/')
        {
            pathPrefix.pop_back();
        }
    }

    bool DeepSeekClient::SendHttpsPost(const std::string& path,
                                       const std::string& body,
                                       std::string& responseBody,
                                       long& statusCode)
    {
        std::string host;
        unsigned short port = 443;
        bool secure = true;
        std::string pathPrefix;
        ParseEndpoint(m_config.llmBaseUrl, host, port, secure, pathPrefix);

        const std::wstring wideHost = ToWide(host);
        const std::wstring widePath = ToWide(pathPrefix + path);

        // 优先使用系统自动代理设置，便于跟随本机网络环境
        HINTERNET session = WinHttpOpen(L"SesameBot/0.1",
                                        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                        WINHTTP_NO_PROXY_NAME,
                                        WINHTTP_NO_PROXY_BYPASS,
                                        0);
        if (session == nullptr)
        {
            session = WinHttpOpen(L"SesameBot/0.1",
                                  WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                  WINHTTP_NO_PROXY_NAME,
                                  WINHTTP_NO_PROXY_BYPASS,
                                  0);
        }
        if (session == nullptr)
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Error, "llm", "WinHttpOpen failed");
            }
            return false;
        }

        const int timeoutMs = static_cast<int>(m_config.llmTimeoutSeconds) * 1000;
        WinHttpSetTimeouts(session, timeoutMs, timeoutMs, timeoutMs, timeoutMs);

        HINTERNET connection = WinHttpConnect(session, wideHost.c_str(), port, 0);
        if (connection == nullptr)
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Error, "llm", "WinHttpConnect failed");
            }
            CloseIfValid(session);
            return false;
        }

        HINTERNET request = WinHttpOpenRequest(connection,
                                               L"POST",
                                               widePath.c_str(),
                                               nullptr,
                                               WINHTTP_NO_REFERER,
                                               WINHTTP_DEFAULT_ACCEPT_TYPES,
                                               secure ? WINHTTP_FLAG_SECURE : 0);
        if (request == nullptr)
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Error, "llm", "WinHttpOpenRequest failed");
            }
            CloseIfValid(connection);
            CloseIfValid(session);
            return false;
        }

        if (!m_allowRedirects)
        {
            DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
            if (!WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy)))
            {
                CloseIfValid(request);
                CloseIfValid(connection);
                CloseIfValid(session);
                return false;
            }
        }
        std::string headerText = "Content-Type: application/json\r\nAccept: application/json\r\n";
        if (!m_apiKey.empty()) headerText += "Authorization: Bearer " + m_apiKey + "\r\n";
        const std::wstring wideHeaders = ToWide(headerText);

        const BOOL sent = WinHttpSendRequest(request,
                                             wideHeaders.c_str(),
                                             static_cast<DWORD>(-1L),
                                             const_cast<char*>(body.data()),
                                             static_cast<DWORD>(body.size()),
                                             static_cast<DWORD>(body.size()),
                                             0);
        if (!sent)
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Error, "llm",
                                "WinHttpSendRequest failed, code=" +
                                    std::to_string(GetLastError()));
            }
            CloseIfValid(request);
            CloseIfValid(connection);
            CloseIfValid(session);
            return false;
        }

        if (!WinHttpReceiveResponse(request, nullptr))
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Error, "llm",
                                "WinHttpReceiveResponse failed, code=" +
                                    std::to_string(GetLastError()));
            }
            CloseIfValid(request);
            CloseIfValid(connection);
            CloseIfValid(session);
            return false;
        }

        DWORD code = 0;
        DWORD codeSize = sizeof(code);
        WinHttpQueryHeaders(request,
                            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX,
                            &code,
                            &codeSize,
                            WINHTTP_NO_HEADER_INDEX);
        statusCode = static_cast<long>(code);

        responseBody.clear();
        char buffer[8192];
        DWORD available = 0;
        while (WinHttpQueryDataAvailable(request, &available) && available > 0)
        {
            const DWORD toRead = (available > sizeof(buffer)) ? static_cast<DWORD>(sizeof(buffer))
                                                              : available;
            DWORD read = 0;
            if (!WinHttpReadData(request, buffer, toRead, &read) || read == 0)
            {
                break;
            }
            responseBody.append(buffer, read);
        }

        CloseIfValid(request);
        CloseIfValid(connection);
        CloseIfValid(session);
        return true;
    }

    ChatResponse DeepSeekClient::Chat(const std::vector<ChatMessage>& messages,
                                      const std::vector<ToolDefinition>& tools,
                                      const LlmOptions& options)
    {
        ChatResponse response;

        if (m_apiKey.empty() && !m_config.llmApiKeyEnv.empty())
        {
            response.failureReason =
                "api key is empty, set environment variable " + m_config.llmApiKeyEnv;
            return response;
        }

        const std::string body = BuildRequestBody(messages, tools, options);
        if (m_logger)
        {
            m_logger->Write(LogLevel::Debug, "llm",
                            "request bytes=" + std::to_string(body.size()) +
                                " tools=" + std::to_string(tools.size()));
        }

        std::string responseBody;
        long statusCode = 0;
        if (!SendHttpsPost("/chat/completions", body, responseBody, statusCode))
        {
            response.failureReason = "transport failure";
            return response;
        }

        if (statusCode < 200 || statusCode >= 300)
        {
            // 400 基本都出在消息序列形态上（assistant 前没有 user、空 content 等）。
            // 把角色序列写进日志，下次不用靠猜就能定位是哪一段历史不合法
            if (m_logger)
            {
                std::string roles;
                const std::size_t reported = messages.size() > 60 ? 60 : messages.size();
                for (std::size_t index = 0; index < reported; ++index)
                {
                    if (index != 0)
                    {
                        roles += ",";
                    }
                    roles += RoleToText(messages[index].GetRole());
                }
                if (messages.size() > reported)
                {
                    roles += ",...";
                }

                m_logger->Write(LogLevel::Warn, "llm",
                                "http " + std::to_string(statusCode) +
                                    " request roles=[" + roles + "] messages=" +
                                    std::to_string(messages.size()));
            }

            ChatResponse errorResponse = ParseResponseBody(responseBody);
            if (!errorResponse.failureReason.empty())
            {
                response.failureReason =
                    "http " + std::to_string(statusCode) + ": " + errorResponse.failureReason;
            }
            else
            {
                response.failureReason = "http " + std::to_string(statusCode);
            }
            return response;
        }

        ChatResponse parsed = ParseResponseBody(responseBody);
        if (m_logger)
        {
            m_logger->Write(LogLevel::Debug, "llm",
                            "response ok=" + std::string(parsed.succeeded ? "true" : "false") +
                                " promptTokens=" + std::to_string(parsed.promptTokens) +
                                " completionTokens=" +
                                std::to_string(parsed.completionTokens) +
                                " toolCalls=" + std::to_string(parsed.toolCalls.size()));
        }
        return parsed;
    }
}
