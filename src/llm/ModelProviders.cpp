#include "sesame/llm/ModelProviders.h"

#include <algorithm>
#include <fstream>
#include <regex>
#include <stdexcept>
#include <string_view>

#include <windows.h>
#include <wincrypt.h>

#include "sesame/llm/DeepSeekClient.h"

namespace sesame
{
    namespace
    {
        using Json = nlohmann::json;
        constexpr auto LegacyChat = "environment-chat";
        constexpr auto LegacyVision = "environment-vision";

        std::string ProtectKey(const std::string& value, bool encrypt)
        {
            if (value.empty()) return {};
            static constexpr std::string_view hex = "0123456789abcdef";
            std::string bytes = value;
            if (!encrypt)
            {
                if (value.size() % 2 != 0) throw std::runtime_error("无法读取模型密钥");
                bytes.clear();
                for (std::size_t i = 0; i < value.size(); i += 2)
                {
                    const auto high = hex.find(value[i]);
                    const auto low = hex.find(value[i + 1]);
                    if (high == hex.npos || low == hex.npos)
                        throw std::runtime_error("无法读取模型密钥");
                    bytes.push_back(static_cast<char>(high * 16 + low));
                }
            }
            DATA_BLOB source{static_cast<DWORD>(bytes.size()),
                             reinterpret_cast<BYTE*>(bytes.data())};
            DATA_BLOB destination{};
            const BOOL ok = encrypt
                ? CryptProtectData(&source, L"SesameBot model key", nullptr, nullptr, nullptr,
                                   CRYPTPROTECT_UI_FORBIDDEN, &destination)
                : CryptUnprotectData(&source, nullptr, nullptr, nullptr, nullptr,
                                     CRYPTPROTECT_UI_FORBIDDEN, &destination);
            if (!ok) throw std::runtime_error(encrypt ? "无法加密模型密钥" : "无法读取模型密钥");
            const std::unique_ptr<void, decltype(&LocalFree)> buffer(destination.pbData, LocalFree);
            if (!encrypt)
                return {reinterpret_cast<const char*>(destination.pbData), destination.cbData};

            std::string encoded;
            encoded.reserve(destination.cbData * 2);
            for (DWORD i = 0; i < destination.cbData; ++i)
            {
                const BYTE byte = destination.pbData[i];
                encoded += hex[byte >> 4];
                encoded += hex[byte & 15];
            }
            return encoded;
        }

        Json Choice(const std::string& id, const std::string& model)
        {
            return {{"provider", id}, {"model", model}};
        }

        Json Defaults(const RuntimeConfig& config)
        {
            Json vision = config.visionModel.empty() ? Json(nullptr) :
                Choice(LegacyVision, config.visionModel);
            return {{"providers", Json::array()}, {"chat", Choice(LegacyChat, config.llmModel)},
                    {"vision", std::move(vision)}, {"plugins", Json::object()}};
        }

        void ValidateEndpoint(const std::string& url)
        {
            static const std::regex pattern(
                R"(^(https?)://([a-zA-Z0-9.-]+)(?::([0-9]{1,5}))?(/[a-zA-Z0-9._~!$&'()*+,;=:@%/-]*)?$)");
            std::smatch match;
            if (url.size() > 500 || !std::regex_match(url, match, pattern) ||
                (match[3].matched && (std::stoi(match[3]) == 0 || std::stoi(match[3]) > 65535)))
                throw std::invalid_argument("API 地址须为有效的 HTTP 或 HTTPS Base URL");
            if (match[1] == "http" && match[2] != "127.0.0.1" && match[2] != "localhost")
                throw std::invalid_argument("HTTP 仅用于本机提供商，远程提供商请使用 HTTPS");
        }
    }

    std::shared_ptr<ILlmClient> ModelRouting::ForPlugin(const std::string& name, bool image) const
    {
        const auto found = plugins.find(name);
        if (found != plugins.end()) return found->second;
        return image ? vision : chat;
    }

    ModelProviders::ModelProviders(const RuntimeConfig& config, std::filesystem::path file,
                                   std::shared_ptr<ILogger> logger)
        : m_config(config), m_file(std::move(file)), m_logger(std::move(logger)),
          m_settings(Defaults(config))
    {
        m_routing = Build(m_settings);
        // 已有部署首次保存前仍可读取原有加密配置。
        const auto source = std::filesystem::exists(m_file) ? m_file :
            std::filesystem::path("data/model-providers.json");
        if (std::ifstream input(source, std::ios::binary); input)
        {
            try
            {
                Json saved = Json::parse(input);
                auto routing = Build(saved);
                m_settings = std::move(saved);
                m_routing = std::move(routing);
            }
            catch (const std::exception&)
            {
                if (m_logger) m_logger->Write(LogLevel::Warn, "llm",
                    "model provider configuration could not be loaded, using framework defaults");
            }
        }
    }

    ModelRouting ModelProviders::Build(const Json& settings) const
    {
        struct Source
        {
            std::string label;
            std::vector<std::string> models;
            RuntimeConfig config;
            std::string key;
            bool custom = false;
        };
        std::map<std::string, Source> sources;
        sources.emplace(LegacyChat, Source{"框架配置 · 对话", {m_config.llmModel}, m_config,
            DeepSeekClient::ResolveApiKey(m_config.llmApiKeyEnv)});
        if (!m_config.visionModel.empty())
        {
            auto config = m_config;
            config.llmBaseUrl = m_config.visionBaseUrl;
            config.llmApiKeyEnv = m_config.visionApiKeyEnv;
            config.webSearchEnabled = false;
            sources.emplace(LegacyVision, Source{"框架配置 · 视觉", {m_config.visionModel}, config,
                DeepSeekClient::ResolveApiKey(config.llmApiKeyEnv)});
        }

        const auto& providers = settings.at("providers");
        if (!providers.is_array() || providers.size() > 40)
            throw std::invalid_argument("最多可添加 40 个提供商");
        static const std::regex idPattern("[a-zA-Z0-9_-]{1,64}");
        for (const auto& item : providers)
        {
            const auto id = item.at("id").get<std::string>();
            const auto name = item.at("name").get<std::string>();
            auto models = item.at("models").get<std::vector<std::string>>();
            auto config = m_config;
            config.llmBaseUrl = item.at("baseUrl").get<std::string>();
            ValidateEndpoint(config.llmBaseUrl);
            const auto encrypted = item.value("protectedKey", std::string());
            auto key = ProtectKey(encrypted, false);
            if (!std::regex_match(id, idPattern) || id == LegacyVision || name.empty() ||
                name.size() > 120 || models.empty() || models.size() > 40)
                throw std::invalid_argument("请填写提供商名称及至少一个模型 ID（最多 40 个）");
            for (const auto& model : models)
            {
                if (model.empty() || model.size() > 160 ||
                    model.find_first_of(" \r\n\t") != std::string::npos ||
                    std::count(models.begin(), models.end(), model) != 1)
                    throw std::invalid_argument("模型 ID 不可重复、留空或含空格");
            }
            config.llmApiKeyEnv = key.empty() ? "" : "provider";
            config.webSearchEnabled = false;
            if (!sources.emplace(id, Source{name, std::move(models), std::move(config),
                                           std::move(key), true}).second)
                throw std::invalid_argument("提供商 ID 重复");
        }

        using Client = std::shared_ptr<ILlmClient>;
        std::map<std::pair<std::string, std::string>, Client> clients;
        const auto resolve = [&](const Json& choice) -> Client {
            auto provider = choice.at("provider").get<std::string>();
            if (provider == LegacyVision && m_config.visionModel.empty()) provider = LegacyChat;
            const auto model = choice.at("model").get<std::string>();
            const auto found = sources.find(provider);
            if (found == sources.end())
                throw std::invalid_argument("有模型引用了不存在的提供商");
            const auto& source = found->second;
            if (source.custom && std::find(source.models.begin(), source.models.end(), model) ==
                source.models.end())
                throw std::invalid_argument("有配置引用了已移除的模型");
            const auto cacheKey = std::make_pair(provider, source.custom ? model : source.models.front());
            const auto cached = clients.find(cacheKey);
            if (cached != clients.end()) return cached->second;
            auto config = source.config;
            config.llmModel = cacheKey.second;
            auto client = std::make_shared<DeepSeekClient>(std::move(config), source.key, m_logger,
                                                           !source.custom);
            clients.emplace(cacheKey, client);
            return client;
        };

        ModelRouting routing;
        routing.chat = resolve(settings.at("chat"));
        auto chatProvider = settings.at("chat").at("provider").get<std::string>();
        if (chatProvider == LegacyVision && m_config.visionModel.empty()) chatProvider = LegacyChat;
        const auto& source = sources.at(chatProvider);
        routing.chatProvider = source.label;
        routing.chatReady = !source.key.empty() || source.config.llmApiKeyEnv.empty();
        routing.vision = settings.at("vision").is_null() ? routing.chat : resolve(settings.at("vision"));
        const auto& plugins = settings.at("plugins");
        if (!plugins.is_object() || plugins.size() > 128)
            throw std::invalid_argument("插件模型设置无效");
        for (const auto& item : plugins.items())
            routing.plugins.emplace(item.key(), resolve(item.value()));
        return routing;
    }

    ModelRouting ModelProviders::Snapshot() const
    {
        std::lock_guard lock(m_mutex);
        return m_routing;
    }

    Json ModelProviders::PublicSettings() const
    {
        Json result = m_settings;
        result["revision"] = m_revision;
        for (auto& item : result["providers"])
        {
            item["keyConfigured"] = !item.value("protectedKey", std::string()).empty();
            item.erase("protectedKey");
        }
        const auto addEnvironment = [&](const char* id, const char* name, const std::string& url,
                                        const std::string& model, const std::string& keyEnv) {
            result["providers"].push_back({{"id", id}, {"name", name}, {"baseUrl", url},
                {"models", Json::array({model})}, {"inherited", true},
                {"keyConfigured", !DeepSeekClient::ResolveApiKey(keyEnv).empty()}});
        };
        addEnvironment(LegacyChat, "框架配置 · 对话", m_config.llmBaseUrl,
                       m_config.llmModel, m_config.llmApiKeyEnv);
        if (!m_config.visionModel.empty())
            addEnvironment(LegacyVision, "框架配置 · 视觉", m_config.visionBaseUrl,
                           m_config.visionModel, m_config.visionApiKeyEnv);
        const auto syncEnvironmentModel = [&](Json& choice) {
            if (choice.is_null()) return;
            if (choice["provider"] == LegacyVision && m_config.visionModel.empty())
                choice["provider"] = LegacyChat;
            if (choice["provider"] == LegacyChat) choice["model"] = m_config.llmModel;
            if (choice["provider"] == LegacyVision) choice["model"] = m_config.visionModel;
        };
        syncEnvironmentModel(result["chat"]);
        syncEnvironmentModel(result["vision"]);
        for (auto& item : result["plugins"]) syncEnvironmentModel(item);
        return result;
    }

    Json ModelProviders::Settings() const
    {
        std::lock_guard lock(m_mutex);
        return PublicSettings();
    }

    Json ModelProviders::Save(const Json& request)
    {
        std::lock_guard lock(m_mutex);
        if (request.at("revision") != m_revision)
            throw std::invalid_argument("配置已在其他窗口更新，请重新加载");
        const auto& providers = request.at("providers");
        if (!providers.is_array() || providers.size() > 40)
            throw std::invalid_argument("最多可添加 40 个提供商");
        const auto cleanChoice = [](const Json& choice) -> Json {
            return Choice(choice.at("provider").get<std::string>(),
                          choice.at("model").get<std::string>());
        };
        Json next = {{"providers", Json::array()}, {"chat", cleanChoice(request.at("chat"))},
                     {"vision", nullptr}, {"plugins", Json::object()}};
        if (!request.at("vision").is_null()) next["vision"] = cleanChoice(request.at("vision"));
        if (!request.at("plugins").is_object() || request.at("plugins").size() > 128)
            throw std::invalid_argument("插件模型设置无效");
        for (const auto& item : request.at("plugins").items())
            next["plugins"][item.key()] = cleanChoice(item.value());
        for (const auto& item : providers)
        {
            const auto id = item.at("id").get<std::string>();
            auto url = item.at("baseUrl").get<std::string>();
            ValidateEndpoint(url);
            while (url.back() == '/') url.pop_back();
            const auto key = item.value("apiKey", std::string());
            if (key.size() > 4096 || key.find_first_of("\r\n") != std::string::npos ||
                key.find('\0') != std::string::npos)
                throw std::invalid_argument("API Key 格式无效");
            std::string encrypted;
            if (!key.empty()) encrypted = ProtectKey(key, true);
            else if (!item.value("clearKey", false))
            {
                for (const auto& old : m_settings.at("providers"))
                {
                    if (old.at("id") == id && old.at("baseUrl") == url)
                        encrypted = old.value("protectedKey", std::string());
                }
            }
            next["providers"].push_back({{"id", id}, {"name", item.at("name")},
                {"baseUrl", url}, {"models", item.at("models")}, {"protectedKey", encrypted}});
        }

        auto routing = Build(next);
        if (m_file.has_parent_path()) std::filesystem::create_directories(m_file.parent_path());
        auto temporary = m_file;
        temporary += ".tmp";
        {
            std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
            output << next.dump(2);
            output.close();
            if (!output) throw std::runtime_error("模型配置写入失败");
        }
        if (!MoveFileExW(temporary.c_str(), m_file.c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error("模型配置保存失败");
        m_settings = std::move(next);
        m_routing = std::move(routing);
        ++m_revision;
        return PublicSettings();
    }
}
