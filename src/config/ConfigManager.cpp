#include "sesame/config/ConfigManager.h"

#include <cstdlib>
#include <string>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace sesame
{
    namespace
    {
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

        // 外部 MCP 服务器配置和启动时要记录的解析错误。
        config.mcpServers = McpServerConfig::ParseList(
            ReadEnvironment("SESAME_MCP_SERVERS", std::string()), config.mcpConfigWarning);

        m_config = config;
        return m_config;
    }
}
