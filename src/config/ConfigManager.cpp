#include "sesame/config/ConfigManager.h"

#include <cstdlib>
#include <limits>
#include <stdexcept>
#include <string>
#include <type_traits>

#include <nlohmann/json.hpp>

#include "sesame/config/ConfigFiles.h"

#if defined(_WIN32)
#include <windows.h>
#endif

namespace sesame
{
    namespace
    {
        using Json = nlohmann::json;

        template <typename T>
        void ReadSetting(const Json& config, const char* key, T& value,
                         std::uint64_t minimum = 0,
                         std::uint64_t maximum = std::numeric_limits<std::uint64_t>::max())
        {
            const auto setting = config.find(key);
            if (setting == config.end() || setting->is_null()) return;

            if constexpr (std::is_same_v<T, std::string> || std::is_same_v<T, bool>)
            {
                if (setting->get_ptr<const T*>())
                {
                    value = setting->get<T>();
                    return;
                }
            }
            else if (setting->is_number_unsigned() ||
                     (setting->is_number_integer() && setting->get<std::int64_t>() >= 0))
            {
                const auto number = setting->get<std::uint64_t>();
                if (number >= minimum && number <= maximum &&
                    number <= std::numeric_limits<T>::max())
                {
                    value = static_cast<T>(number);
                    return;
                }
            }
            throw std::invalid_argument(std::string("Invalid field '") + key + "'");
        }

        void ReadList(const Json& config, const char* key, std::string& value)
        {
            const auto setting = config.find(key);
            if (setting == config.end() || setting->is_null()) return;
            if (setting->is_string())
            {
                value = setting->get<std::string>();
                return;
            }
            if (!setting->is_array())
                throw std::invalid_argument(std::string("Expected a string array in '") + key + "'");

            value.clear();
            for (const auto& entry : *setting)
            {
                if (!entry.is_string())
                    throw std::invalid_argument(std::string("Expected string entries in '") + key + "'");
                if (!value.empty()) value += ',';
                value += entry.get_ref<const std::string&>();
            }
        }

        void ApplyFrameworkConfig(const Json& json, RuntimeConfig& config)
        {
            ReadSetting(json, "listen_host", config.listenHost);
            ReadSetting(json, "listen_port", config.listenPort, 1, 65535);
            ReadSetting(json, "access_token", config.accessToken);
            ReadSetting(json, "max_agent_steps", config.maxAgentSteps);
            ReadSetting(json, "message_worker_count", config.messageWorkerCount, 1, 32);
            ReadSetting(json, "llm_timeout_seconds", config.llmTimeoutSeconds);
            ReadSetting(json, "tool_timeout_seconds", config.toolTimeoutSeconds);
            ReadSetting(json, "history_limit", config.historyLimit);
            ReadSetting(json, "continuation_window_seconds", config.continuationWindowSeconds);
            ReadSetting(json, "reply_cooldown_seconds", config.replyCooldownSeconds);
            ReadSetting(json, "gate_on_continuation", config.gateOnContinuation);
            ReadSetting(json, "llm_base_url", config.llmBaseUrl);
            ReadSetting(json, "llm_model", config.llmModel);
            ReadSetting(json, "web_search", config.webSearchEnabled);
            ReadSetting(json, "llm_api_key_env", config.llmApiKeyEnv);
            ReadSetting(json, "log_level", config.logLevel);
            ReadSetting(json, "plugin_directory", config.pluginDirectory);
            ReadSetting(json, "persona_directory", config.personaDirectory);
            ReadSetting(json, "persona_name", config.personaName);
            ReadSetting(json, "storage_path", config.storagePath);
            ReadSetting(json, "log_path", config.logPath);
            ReadSetting(json, "onebot_mode", config.oneBotMode);
            ReadSetting(json, "onebot_client_url", config.oneBotClientUrl);
            ReadSetting(json, "onebot_client_token", config.oneBotClientToken);
            ReadSetting(json, "dry_run", config.dryRun);
            ReadSetting(json, "proactive_interval_minutes", config.proactiveIntervalMinutes);
            ReadSetting(json, "http_timeout_seconds", config.httpTimeoutSeconds);
            ReadSetting(json, "vision_model", config.visionModel);
            ReadSetting(json, "vision_base_url", config.visionBaseUrl);
            ReadSetting(json, "vision_api_key_env", config.visionApiKeyEnv);
            ReadSetting(json, "vision_max_image_bytes", config.visionMaxImageBytes);
            ReadSetting(json, "webui_enabled", config.webUiEnabled);
            ReadSetting(json, "webui_token", config.webUiToken);
            ReadSetting(json, "webui_directory", config.webUiDirectory);
            ReadSetting(json, "history_inject_turns", config.historyInjectTurns);
            ReadSetting(json, "run_seconds", config.runSeconds);
            ReadSetting(json, "webui_port", config.webUiPort, 1, 65535);
            ReadSetting(json, "proactive_active_start", config.proactiveActiveStart, 0, 23);
            ReadSetting(json, "proactive_active_end", config.proactiveActiveEnd, 0, 24);
            ReadList(json, "wake_words", config.wakeWords);
            ReadList(json, "master_ids", config.masterIds);
            ReadList(json, "admin_ids", config.adminIds);
            ReadList(json, "proactive_groups", config.proactiveGroups);
        }

#if defined(_WIN32)
        // 把 UTF-16 文本转换为 UTF-8，保证中文环境变量不丢失
        std::string WideToUtf8(const wchar_t* text, int length)
        {
            if (text == nullptr || length <= 0)
            {
                return std::string();
            }

            const int required = WideCharToMultiByte(CP_UTF8, 0, text, length, nullptr, 0,
                                                     nullptr, nullptr);
            if (required <= 0)
            {
                return std::string();
            }

            std::string result(static_cast<std::size_t>(required), '\0');
            WideCharToMultiByte(CP_UTF8, 0, text, length, result.data(), required, nullptr,
                                nullptr);
            return result;
        }
#endif
    }

    std::string ConfigManager::ReadEnvironment(const std::string& name,
                                              const std::string& fallback)
    {
#if defined(_WIN32)
        // Windows 下 std::getenv 返回 ANSI 编码，中文会被破坏；
        // 改用宽字符 API 读取后再转 UTF-8
        const std::wstring wideName(name.begin(), name.end());
        wchar_t buffer[32767] = {0};
        const DWORD length = GetEnvironmentVariableW(wideName.c_str(), buffer, 32767);
        if (length == 0 || length >= 32767)
        {
            return fallback;
        }
        const std::string value = WideToUtf8(buffer, static_cast<int>(length));
        return value.empty() ? fallback : value;
#else
        const char* value = std::getenv(name.c_str());
        if (value == nullptr || value[0] == '\0')
        {
            return fallback;
        }
        return std::string(value);
#endif
    }

    std::uint64_t ConfigManager::ReadEnvironmentNumber(const std::string& name,
                                                       std::uint64_t fallback)
    {
        const std::string raw = ReadEnvironment(name, std::string());
        if (raw.empty())
        {
            return fallback;
        }

        try
        {
            const unsigned long long parsed = std::stoull(raw);
            if (parsed == 0)
            {
                return fallback;
            }
            return static_cast<std::uint64_t>(parsed);
        }
        catch (...)
        {
            return fallback;
        }
    }

    RuntimeConfig ConfigManager::Load()
    {
        RuntimeConfig config;

        // 环境变量名统一使用 SESAME_ 前缀，避免与系统变量冲突
        config.listenHost = ReadEnvironment("SESAME_LISTEN_HOST", config.listenHost);
        config.listenPort = static_cast<std::uint16_t>(
            ReadEnvironmentNumber("SESAME_LISTEN_PORT", config.listenPort));
        config.accessToken = ReadEnvironment("SESAME_ACCESS_TOKEN", config.accessToken);

        config.maxAgentSteps = static_cast<std::size_t>(
            ReadEnvironmentNumber("SESAME_MAX_AGENT_STEPS", config.maxAgentSteps));
        config.llmTimeoutSeconds = static_cast<std::size_t>(
            ReadEnvironmentNumber("SESAME_LLM_TIMEOUT_SECONDS", config.llmTimeoutSeconds));
        config.toolTimeoutSeconds = static_cast<std::size_t>(
            ReadEnvironmentNumber("SESAME_TOOL_TIMEOUT_SECONDS", config.toolTimeoutSeconds));
        config.historyLimit = static_cast<std::size_t>(
            ReadEnvironmentNumber("SESAME_HISTORY_LIMIT", config.historyLimit));
        config.continuationWindowSeconds = static_cast<std::size_t>(
            ReadEnvironmentNumber("SESAME_CONTINUATION_WINDOW_SECONDS",
                                  config.continuationWindowSeconds));

        config.replyCooldownSeconds = static_cast<std::size_t>(
            ReadEnvironmentNumber("SESAME_REPLY_COOLDOWN_SECONDS",
                                  config.replyCooldownSeconds));

        // 窗口内语义门默认关闭；开启后会出现"该回却没回"的概率性丢消息
        const std::string gateOnContinuationText =
            ReadEnvironment("SESAME_GATE_ON_CONTINUATION", std::string());
        if (!gateOnContinuationText.empty())
        {
            config.gateOnContinuation = (gateOnContinuationText == "1" ||
                                         gateOnContinuationText == "true" ||
                                         gateOnContinuationText == "yes");
        }

        config.llmBaseUrl = ReadEnvironment("SESAME_LLM_BASE_URL", config.llmBaseUrl);
        config.llmModel = ReadEnvironment("SESAME_LLM_MODEL", config.llmModel);
        config.webSearchEnabled =
            ReadEnvironment("SESAME_WEB_SEARCH", "0") == "1";
        config.llmApiKeyEnv = ReadEnvironment("SESAME_LLM_API_KEY_ENV", config.llmApiKeyEnv);

        config.logLevel = ReadEnvironment("SESAME_LOG_LEVEL", config.logLevel);
        config.pluginDirectory = ReadEnvironment("SESAME_PLUGIN_DIRECTORY",
                                                 config.pluginDirectory);
        config.personaDirectory =
            ReadEnvironment("SESAME_PERSONA_DIRECTORY", config.personaDirectory);
        config.personaName = ReadEnvironment("SESAME_PERSONA_NAME", config.personaName);
        config.wakeWords = ReadEnvironment("SESAME_WAKE_WORDS", config.wakeWords);
        config.storagePath = ReadEnvironment("SESAME_STORAGE_PATH", config.storagePath);
        config.logPath = ReadEnvironment("SESAME_LOG_PATH", config.logPath);
        config.oneBotMode = ReadEnvironment("SESAME_ONEBOT_MODE", config.oneBotMode);
        config.oneBotClientUrl =
            ReadEnvironment("SESAME_ONEBOT_CLIENT_URL", config.oneBotClientUrl);
        config.oneBotClientToken =
            ReadEnvironment("SESAME_ONEBOT_CLIENT_TOKEN", config.oneBotClientToken);

        const std::string dryRunText = ReadEnvironment("SESAME_DRY_RUN", std::string());
        config.dryRun = (dryRunText == "1" || dryRunText == "true" || dryRunText == "yes");

        config.masterIds = ReadEnvironment("SESAME_MASTER_IDS", config.masterIds);
        config.adminIds = ReadEnvironment("SESAME_ADMIN_IDS", config.adminIds);
        config.proactiveGroups =
            ReadEnvironment("SESAME_PROACTIVE_GROUPS", config.proactiveGroups);
        config.proactiveIntervalMinutes = static_cast<std::size_t>(
            ReadEnvironmentNumber("SESAME_PROACTIVE_INTERVAL_MINUTES",
                                  config.proactiveIntervalMinutes));
        config.proactiveActiveStart = static_cast<std::size_t>(
            ReadEnvironmentNumber("SESAME_PROACTIVE_ACTIVE_START",
                                  config.proactiveActiveStart));
        config.proactiveActiveEnd = static_cast<std::size_t>(
            ReadEnvironmentNumber("SESAME_PROACTIVE_ACTIVE_END",
                                  config.proactiveActiveEnd));
        config.httpTimeoutSeconds = static_cast<std::size_t>(
            ReadEnvironmentNumber("SESAME_HTTP_TIMEOUT_SECONDS", config.httpTimeoutSeconds));
        config.visionModel = ReadEnvironment("SESAME_VISION_MODEL", config.visionModel);
        config.visionBaseUrl = ReadEnvironment("SESAME_VISION_BASE_URL", config.visionBaseUrl);
        config.visionApiKeyEnv =
            ReadEnvironment("SESAME_VISION_API_KEY_ENV", config.visionApiKeyEnv);
        config.visionMaxImageBytes = static_cast<std::size_t>(
            ReadEnvironmentNumber("SESAME_VISION_MAX_IMAGE_BYTES", config.visionMaxImageBytes));

        const std::string webUiEnabledText = ReadEnvironment("SESAME_WEBUI_ENABLED", std::string());
        if (!webUiEnabledText.empty())
        {
            config.webUiEnabled =
                (webUiEnabledText == "1" || webUiEnabledText == "true" || webUiEnabledText == "yes");
        }
        config.webUiPort = static_cast<std::size_t>(
            ReadEnvironmentNumber("SESAME_WEBUI_PORT", config.webUiPort));
        config.webUiToken = ReadEnvironment("SESAME_WEBUI_TOKEN", config.webUiToken);
        config.webUiDirectory = ReadEnvironment("SESAME_WEBUI_DIRECTORY", config.webUiDirectory);
        config.historyInjectTurns = static_cast<std::size_t>(
            ReadEnvironmentNumber("SESAME_HISTORY_INJECT_TURNS", config.historyInjectTurns));

        // 运行时长允许显式设为 0 表示长期运行，因此单独解析而不套用非零回退
        const std::string runSecondsText = ReadEnvironment("SESAME_RUN_SECONDS", std::string());
        if (!runSecondsText.empty())
        {
            try
            {
                config.runSeconds = std::stoull(runSecondsText);
            }
            catch (...)
            {
                config.runSeconds = 0;
            }
        }

        const auto file = ConfigDirectory() / "framework.json";
        const auto json = ReadConfigObject(file);
        try
        {
            ApplyFrameworkConfig(json, config);
        }
        catch (const std::invalid_argument& error)
        {
            throw std::runtime_error(file.u8string() + ": " + error.what());
        }

        // 控制台通过这个 HTTP 接口判断受管进程是否就绪。
        if (!ReadEnvironment("SESAME_CONSOLE_STOP_FILE", "").empty())
            config.webUiEnabled = true;

        const auto servers = json.find("mcp_servers");
        config.mcpServers = McpServerConfig::ParseList(
            servers != json.end() && !servers->is_null() ? servers->dump() :
                ReadEnvironment("SESAME_MCP_SERVERS", ""),
            config.mcpConfigWarning);

        m_config = config;
        return m_config;
    }
}
