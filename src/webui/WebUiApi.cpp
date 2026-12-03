#include "sesame/webui/WebUiApi.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <sstream>
#include <vector>

#include <nlohmann/json.hpp>

#include "sesame/core/SessionHistory.h"
#include "sesame/llm/ModelProviders.h"

namespace sesame
{
    WebUiApi::WebUiApi(const RuntimeConfig& config,
                       BotRuntime& runtime,
                       ToolRegistry& tools,
                       PluginHost& plugins,
                       IOneBotTransport& transport,
                       PersonaProvider& persona,
                       IMessageSender& sender,
                       std::shared_ptr<ILogger> logger, ModelProviders& models)
        : m_config(config),
          m_runtime(runtime),
          m_tools(tools),
          m_plugins(plugins),
          m_transport(transport),
          m_persona(persona),
          m_sender(sender),
          m_logger(std::move(logger)),
          m_models(models),
          m_startedAt(std::chrono::steady_clock::now())
    {
    }

    void WebUiApi::RegisterRoutes(HttpServer& server)
    {
        server.Route("/api/status", [this](const HttpRequest& request) {
            return HandleStatus(request);
        });
        server.Route("/api/models", [this](const HttpRequest& request) {
            return HandleModels(request);
        });
        server.Route("/api/plugins", [this](const HttpRequest& request) {
            return HandlePlugins(request);
        });
        server.Route("/api/tools", [this](const HttpRequest& request) {
            return HandleTools(request);
        });
        server.Route("/api/sessions", [this](const HttpRequest& request) {
            return HandleSessions(request);
        });
        server.Route("/api/turns", [this](const HttpRequest& request) {
            return HandleTurns(request);
        });
        server.Route("/api/personas", [this](const HttpRequest& request) {
            return HandlePersonas(request);
        });
        server.Route("/api/persona", [this](const HttpRequest& request) {
            return HandlePersonaDetail(request);
        });
        server.Route("/api/persona/save", [this](const HttpRequest& request) {
            return HandleSavePersona(request);
        });
        server.Route("/api/persona/create", [this](const HttpRequest& request) {
            return HandleCreatePersona(request);
        });
        server.Route("/api/persona/delete", [this](const HttpRequest& request) {
            return HandleDeletePersona(request);
        });
        server.Route("/api/personas/switch", [this](const HttpRequest& request) {
            return HandleSwitchPersona(request);
        });
        server.Route("/api/send", [this](const HttpRequest& request) {
            return HandleSend(request);
        });
        server.Route("/api/logs", [this](const HttpRequest& request) {
            return HandleLogs(request);
        });
    }

    HttpReply WebUiApi::HandleStatus(const HttpRequest& request)
    {
        (void)request;

        const auto uptime = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::steady_clock::now() - m_startedAt);

        nlohmann::json payload;
        payload["connected"] = m_transport.GetState() == TransportState::Connected;
        payload["transportState"] =
            (m_transport.GetState() == TransportState::Connected) ? "connected"
            : (m_transport.GetState() == TransportState::Listening) ? "listening"
                                                                   : "stopped";
        payload["connections"] = m_transport.GetConnectedAccounts().size();
        payload["uptimeSeconds"] = uptime.count();
        const auto routing = m_models.Snapshot();
        payload["model"] = routing.chat->GetModelName();
        payload["modelProvider"] = routing.chatProvider;
        payload["visionModel"] = routing.vision->GetModelName();
        payload["toolCount"] = m_tools.GetTools().size();
        payload["pluginCount"] = m_plugins.GetPluginCount();
        payload["sessionCount"] = m_runtime.GetSessionCount();
        payload["persona"] = m_persona.GetActiveName();
        payload["personaLoaded"] = m_persona.IsLoadedFromFile();
        payload["personaCards"] = m_persona.ListCards().size();
        payload["wakeWords"] = nlohmann::json::array();
        {
            // 配置里是逗号分隔的字符串，接口返回数组便于前端直接展示
            std::stringstream stream(m_config.wakeWords);
            std::string item;
            while (std::getline(stream, item, ','))
            {
                const std::size_t first = item.find_first_not_of(" \t");
                if (first == std::string::npos)
                {
                    continue;
                }
                const std::size_t last = item.find_last_not_of(" \t");
                payload["wakeWords"].push_back(item.substr(first, last - first + 1));
            }
        }
        payload["continuationWindowSeconds"] = m_config.continuationWindowSeconds;

        // 密钥只回报是否已配置，绝不回传内容
        payload["apiKeyConfigured"] = routing.chatReady;

        return HttpReply::Json(200, payload.dump(-1, ' ', false));
    }

    HttpReply WebUiApi::HandleModels(const HttpRequest& request)
    {
        const auto error = [](int status, const char* message) {
            return HttpReply::Json(status, nlohmann::json({{"error", message}}).dump());
        };
        const auto port = ":" + std::to_string(m_config.webUiPort);
        const auto host = request.GetHeader("host");
        const auto origin = request.GetHeader("origin");
        const auto site = request.GetHeader("sec-fetch-site");
        if ((host != "127.0.0.1" + port && host != "localhost" + port) ||
            (!origin.empty() && origin != "http://" + host) ||
            (!site.empty() && site != "same-origin" && site != "none"))
            return error(403, "请从本机控制台打开模型配置");
        if (request.method == "GET")
        {
            auto settings = m_models.Settings();
            settings["loadedPlugins"] = m_plugins.GetPluginNames();
            return HttpReply::Json(200, settings.dump());
        }
        if (request.method != "POST") return error(405, "请求方法无效");
        const auto contentType = request.GetHeader("content-type");
        if (contentType != "application/json" && contentType.rfind("application/json;", 0) != 0)
            return error(400, "请求需要使用 JSON");
        try
        {
            auto settings = m_models.Save(nlohmann::json::parse(request.body));
            settings["loadedPlugins"] = m_plugins.GetPluginNames();
            return HttpReply::Json(200, settings.dump());
        }
        catch (const nlohmann::json::exception&)
        {
            return error(400, "模型配置格式无效");
        }
        catch (const std::invalid_argument& failure)
        {
            return error(400, failure.what());
        }
        catch (const std::exception&)
        {
            return error(500, "无法保存模型配置或密钥");
        }
    }

    HttpReply WebUiApi::HandlePlugins(const HttpRequest& request)
    {
        (void)request;

        nlohmann::json items = nlohmann::json::array();
        for (const std::string& name : m_plugins.GetPluginNames())
        {
            nlohmann::json item;
            item["name"] = name;
            items.push_back(item);
        }

        nlohmann::json payload;
        payload["count"] = items.size();
        payload["items"] = items;
        return HttpReply::Json(200, payload.dump(-1, ' ', false));
    }

    HttpReply WebUiApi::HandleTools(const HttpRequest& request)
    {
        (void)request;

        nlohmann::json items = nlohmann::json::array();
        for (const ITool* tool : m_tools.GetTools())
        {
            if (tool == nullptr)
            {
                continue;
            }
            nlohmann::json item;
            item["name"] = tool->GetName();
            item["description"] = tool->GetDescription();
            items.push_back(item);
        }

        nlohmann::json payload;
        payload["count"] = items.size();
        payload["items"] = items;
        return HttpReply::Json(200, payload.dump(-1, ' ', false));
    }

    HttpReply WebUiApi::HandleSessions(const HttpRequest& request)
    {
        (void)request;

        nlohmann::json items = nlohmann::json::array();
        IStore* store = m_runtime.GetStore();

        if (store != nullptr && store->IsOpen())
        {
            for (const StoredSessionSummary& summary : store->ListSessions(50))
            {
                nlohmann::json item;
                item["sessionId"] = summary.sessionId;
                item["turnCount"] = summary.turnCount;
                item["lastAt"] = summary.lastAt;
                item["lastText"] = summary.lastText;
                items.push_back(item);
            }
        }

        nlohmann::json payload;
        payload["count"] = items.size();
        payload["items"] = items;
        return HttpReply::Json(200, payload.dump(-1, ' ', false));
    }

    HttpReply WebUiApi::HandleTurns(const HttpRequest& request)
    {
        const std::string sessionId = request.GetQueryValue("sessionId");
        if (sessionId.empty())
        {
            return HttpReply::Json(400, R"({"error":"sessionId is required"})");
        }

        std::size_t limit = 50;
        const std::string limitText = request.GetQueryValue("limit");
        if (!limitText.empty())
        {
            try
            {
                limit = static_cast<std::size_t>(std::max(1, std::min(200, std::stoi(limitText))));
            }
            catch (...)
            {
                limit = 50;
            }
        }

        nlohmann::json items = nlohmann::json::array();
        IStore* store = m_runtime.GetStore();
        if (store != nullptr && store->IsOpen())
        {
            for (const StoredTurn& turn : store->LoadRecentTurns(sessionId, limit))
            {
                nlohmann::json item;
                item["speaker"] = turn.speaker;
                item["text"] = turn.text;
                item["createdAt"] = turn.createdAt;
                items.push_back(item);
            }
        }

        nlohmann::json payload;
        payload["sessionId"] = sessionId;
        payload["count"] = items.size();
        payload["items"] = items;
        return HttpReply::Json(200, payload.dump(-1, ' ', false));
    }

    HttpReply WebUiApi::HandlePersonas(const HttpRequest& request)
    {
        (void)request;

        nlohmann::json items = nlohmann::json::array();
        for (const PersonaCardInfo& card : m_persona.ListCards())
        {
            nlohmann::json item;
            item["name"] = card.name;
            item["sizeBytes"] = card.sizeBytes;
            item["active"] = (card.name == m_persona.GetActiveName());

            // 带上开头一小段，列表里就能看出这张卡写了什么
            std::string content;
            if (m_persona.ReadCard(card.name, content))
            {
                // 按字符边界截断：中文是 3 字节，直接切字节会产生非法 UTF-8
                std::size_t previewLength = std::min<std::size_t>(content.size(), 160);
                while (previewLength > 0 && previewLength < content.size() &&
                       (static_cast<unsigned char>(content[previewLength]) & 0xC0) == 0x80)
                {
                    --previewLength;
                }
                item["preview"] = content.substr(0, previewLength);
                item["lines"] = static_cast<std::size_t>(
                    std::count(content.begin(), content.end(), '\n') + 1);
            }
            items.push_back(item);
        }

        nlohmann::json payload;
        payload["active"] = m_persona.GetActiveName();
        payload["directory"] = m_persona.GetDirectory();
        payload["items"] = items;
        return HttpReply::Json(200, payload.dump(-1, ' ', false));
    }

    HttpReply WebUiApi::HandlePersonaDetail(const HttpRequest& request)
    {
        const std::string name = request.GetQueryValue("name");
        if (name.empty())
        {
            return HttpReply::Json(400, R"({"error":"name is required"})");
        }

        std::string content;
        if (!m_persona.ReadCard(name, content))
        {
            return HttpReply::Json(404, R"({"error":"persona not found"})");
        }

        nlohmann::json payload;
        payload["name"] = name;
        payload["content"] = content;
        payload["active"] = (name == m_persona.GetActiveName());
        payload["sizeBytes"] = content.size();
        return HttpReply::Json(200, payload.dump(-1, ' ', false));
    }

    HttpReply WebUiApi::HandleSavePersona(const HttpRequest& request)
    {
        if (request.method != "POST")
        {
            return HttpReply::Text(405, "method not allowed");
        }

        std::string name;
        std::string content;
        try
        {
            const nlohmann::json body =
                nlohmann::json::parse(request.body.empty() ? "{}" : request.body);
            name = body.value("name", std::string());
            content = body.value("content", std::string());
        }
        catch (...)
        {
            return HttpReply::Json(400, R"({"error":"invalid json body"})");
        }

        if (name.empty())
        {
            return HttpReply::Json(400, R"({"error":"name is required"})");
        }

        std::string error;
        if (!m_persona.WriteCard(name, content, error))
        {
            nlohmann::json payload;
            payload["ok"] = false;
            payload["error"] = error;
            return HttpReply::Json(400, payload.dump(-1, ' ', false));
        }

        if (m_logger)
        {
            m_logger->Write(LogLevel::Info, "webui",
                            "persona card saved: " + name + " (" +
                                std::to_string(content.size()) + " bytes)");
        }

        nlohmann::json payload;
        payload["ok"] = true;
        payload["name"] = name;
        payload["sizeBytes"] = content.size();
        payload["active"] = (name == m_persona.GetActiveName());
        return HttpReply::Json(200, payload.dump(-1, ' ', false));
    }

    HttpReply WebUiApi::HandleCreatePersona(const HttpRequest& request)
    {
        if (request.method != "POST")
        {
            return HttpReply::Text(405, "method not allowed");
        }

        std::string name;
        std::string content;
        try
        {
            const nlohmann::json body =
                nlohmann::json::parse(request.body.empty() ? "{}" : request.body);
            name = body.value("name", std::string());
            content = body.value("content", std::string());
        }
        catch (...)
        {
            return HttpReply::Json(400, R"({"error":"invalid json body"})");
        }

        std::string error;
        if (!m_persona.CreateCard(name, content, error))
        {
            nlohmann::json payload;
            payload["ok"] = false;
            payload["error"] = error;
            return HttpReply::Json(400, payload.dump(-1, ' ', false));
        }

        nlohmann::json payload;
        payload["ok"] = true;
        payload["name"] = name;
        return HttpReply::Json(200, payload.dump(-1, ' ', false));
    }

    HttpReply WebUiApi::HandleDeletePersona(const HttpRequest& request)
    {
        if (request.method != "POST")
        {
            return HttpReply::Text(405, "method not allowed");
        }

        std::string name;
        try
        {
            const nlohmann::json body =
                nlohmann::json::parse(request.body.empty() ? "{}" : request.body);
            name = body.value("name", std::string());
        }
        catch (...)
        {
            return HttpReply::Json(400, R"({"error":"invalid json body"})");
        }

        std::string error;
        if (!m_persona.DeleteCard(name, error))
        {
            nlohmann::json payload;
            payload["ok"] = false;
            payload["error"] = error;
            return HttpReply::Json(400, payload.dump(-1, ' ', false));
        }

        nlohmann::json payload;
        payload["ok"] = true;
        return HttpReply::Json(200, payload.dump(-1, ' ', false));
    }

    HttpReply WebUiApi::HandleSwitchPersona(const HttpRequest& request)
    {
        if (request.method != "POST")
        {
            return HttpReply::Text(405, "method not allowed");
        }

        std::string name;
        try
        {
            const nlohmann::json body = nlohmann::json::parse(request.body.empty() ? "{}"
                                                                                  : request.body);
            name = body.value("name", std::string());
        }
        catch (...)
        {
            return HttpReply::Json(400, R"({"error":"invalid json body"})");
        }

        if (name.empty())
        {
            return HttpReply::Json(400, R"({"error":"name is required"})");
        }

        if (!m_persona.SwitchTo(name))
        {
            nlohmann::json payload;
            payload["ok"] = false;
            payload["error"] = m_persona.GetFailureReason().empty()
                                   ? "cannot switch persona"
                                   : m_persona.GetFailureReason();
            return HttpReply::Json(400, payload.dump(-1, ' ', false));
        }

        if (m_logger)
        {
            m_logger->Write(LogLevel::Info, "webui", "persona switched to " + name);
        }

        nlohmann::json payload;
        payload["ok"] = true;
        payload["active"] = m_persona.GetActiveName();
        return HttpReply::Json(200, payload.dump(-1, ' ', false));
    }

    HttpReply WebUiApi::HandleSend(const HttpRequest& request)
    {
        if (request.method != "POST")
        {
            return HttpReply::Text(405, "method not allowed");
        }

        std::string kind;
        std::string targetText;
        std::string text;
        try
        {
            const nlohmann::json body = nlohmann::json::parse(request.body.empty() ? "{}"
                                                                                  : request.body);
            kind = body.value("kind", std::string("group"));
            targetText = body.value("target", std::string());
            text = body.value("text", std::string());
        }
        catch (...)
        {
            return HttpReply::Json(400, R"({"error":"invalid json body"})");
        }

        std::int64_t targetNumber = 0;
        try
        {
            targetNumber = std::stoll(targetText);
        }
        catch (...)
        {
            return HttpReply::Json(400, R"({"error":"target must be a number"})");
        }

        if (targetNumber <= 0 || text.empty())
        {
            return HttpReply::Json(400, R"({"error":"target and text are required"})");
        }

        const MessageTarget target(kind == "private" ? TargetKind::Private : TargetKind::Group,
                                   targetNumber);
        const bool delivered = m_sender.SendText(target, text);

        nlohmann::json payload;
        payload["ok"] = delivered;
        if (!delivered)
        {
            payload["error"] = "send failed, check the protocol connection";
        }
        return HttpReply::Json(delivered ? 200 : 502, payload.dump(-1, ' ', false));
    }

    HttpReply WebUiApi::HandleLogs(const HttpRequest& request)
    {
        std::size_t lines = 120;
        const std::string linesText = request.GetQueryValue("lines");
        if (!linesText.empty())
        {
            try
            {
                lines = static_cast<std::size_t>(std::max(10, std::min(1000, std::stoi(linesText))));
            }
            catch (...)
            {
                lines = 120;
            }
        }

        nlohmann::json payload;
        payload["text"] = ReadLogTail(lines);
        return HttpReply::Json(200, payload.dump(-1, ' ', false));
    }

    std::string WebUiApi::ReadLogTail(std::size_t lines) const
    {
        if (m_config.logPath.empty())
        {
            return std::string("logging to console only\n");
        }

        std::ifstream stream(std::filesystem::u8path(m_config.logPath), std::ios::binary);
        if (!stream.is_open())
        {
            return std::string("log file not available: ") + m_config.logPath + "\n";
        }

        // 日志可能很大，只读尾部一段再说
        stream.seekg(0, std::ios::end);
        const std::streamoff size = stream.tellg();
        const std::streamoff window = 256 * 1024;
        const std::streamoff start = (size > window) ? size - window : 0;
        stream.seekg(start, std::ios::beg);

        std::ostringstream buffer;
        buffer << stream.rdbuf();
        const std::string content = buffer.str();

        // 从尾部往前数够 N 行
        std::vector<std::string> collected;
        std::size_t position = content.size();
        while (position > 0 && collected.size() <= lines)
        {
            const std::size_t previous = content.rfind('\n', position == content.size()
                                                                  ? position
                                                                  : position - 1);
            if (previous == std::string::npos)
            {
                collected.push_back(content.substr(0, position));
                break;
            }
            collected.push_back(content.substr(previous + 1, position - previous - 1));
            position = previous;
        }

        std::string result;
        for (auto iterator = collected.rbegin(); iterator != collected.rend(); ++iterator)
        {
            if (!iterator->empty())
            {
                result += *iterator;
                result += '\n';
            }
        }
        return result;
    }
}
