#include <algorithm>
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shlwapi.h>

// GDI+ 头文件依赖 min/max 宏，项目里可能禁用了它们
#ifdef NOMINMAX
#include <algorithm>
using std::max;
using std::min;
#endif


#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <iostream>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>


#include "sesame/config/ConfigManager.h"
#include "sesame/config/ConfigFiles.h"
#include "sesame/config/PersonaProvider.h"
#include "sesame/core/AgentLoop.h"
#include "sesame/core/BotMessageTracker.h"
#include "sesame/core/BotRuntime.h"
#include "sesame/core/InboundMessageHandler.h"
#include "sesame/core/LlmSemanticGate.h"
#include "sesame/llm/ModelProviders.h"
#include "sesame/core/MessageSender.h"
#include "sesame/core/MessageContext.h"
#include "sesame/core/ProactiveScheduler.h"
#include "sesame/core/RoleMarker.h"
#include "sesame/core/TaskScheduler.h"
#include "sesame/core/WakeupPolicy.h"
#include "sesame/llm/DeepSeekClient.h"
#include "sesame/logging/FileLogger.h"
#include "sesame/logging/Logger.h"
#include "sesame/mcp/McpToolProvider.h"
#include "sesame/net/HttpClient.h"
#include "sesame/transport/platform/Sha1Base64.h"
#include "sesame/plugin/PluginHost.h"
#include "sesame/storage/SqliteStore.h"
#include "sesame/tools/BasicTools.h"
#include "sesame/tools/WorkspaceTool.h"
#include "sesame/tools/WebSearchTools.h"
#include "sesame/transport/onebot/OneBotClientTransport.h"
#include "sesame/transport/onebot/OneBotMessageLookup.h"
#include "sesame/transport/onebot/OneBotMessageSender.h"
#include "sesame/transport/onebot/OneBotTransport.h"
#include "sesame/webui/HttpServer.h"
#include "sesame/webui/WebUiApi.h"

namespace
{
    // 内置回退人设，在没有人设文件时保证系统仍然可用
    const char* FALLBACK_PERSONA =
        "你是一个 QQ 群里的中文机器人，说话简洁自然，不超过八十个字。"
        "不使用 Markdown，不列举项目符号，像群友聊天一样回答。";

    // 补充规则，约束模型不暴露内部机制
    const char* EXTRA_RULES =
        "工具调用只用于执行动作或取回信息，不要向用户复述工具名、参数或内部流程。"
        "不确定的事实不要编造，直接说明不知道。"
        "工具失败就是没拿到数据，如实说这次没取到，不要拿印象里的新闻、榜单、数字凑答案。\n"
        "最终回复只写实际要发出去的话，直接从第一句开口。"
        "上下文中的 [我]、[HH:MM:SS]、[QQ号]、[元信息] 和行末的 #消息ID 都是阅读标记。"
        "例如要接话，就只写「你倒是负责配合好，我负责挨打」。"
        "即使之前的机器人发言带了这些标记，也不要在新回复开头或结尾仿写。";

    // 把配置里的日志级别文本转换为枚举，无法识别时回退到 Info
    sesame::LogLevel ParseLogLevel(const std::string& text)
    {
        if (text == "Trace")
        {
            return sesame::LogLevel::Trace;
        }
        if (text == "Debug")
        {
            return sesame::LogLevel::Debug;
        }
        if (text == "Warn")
        {
            return sesame::LogLevel::Warn;
        }
        if (text == "Error")
        {
            return sesame::LogLevel::Error;
        }
        if (text == "Fatal")
        {
            return sesame::LogLevel::Fatal;
        }
        return sesame::LogLevel::Info;
    }

    // 把连接状态转成可读文本
    const char* StateToText(sesame::TransportState state)
    {
        switch (state)
        {
        case sesame::TransportState::Stopped:
            return "stopped";
        case sesame::TransportState::Listening:
            return "listening";
        case sesame::TransportState::Connected:
            return "connected";
        default:
            return "unknown";
        }
    }

    // 把逗号分隔的文本拆成列表，自动去除空白并忽略空项
    std::vector<std::string> SplitCommaList(const std::string& text)
    {
        std::vector<std::string> items;
        std::stringstream stream(text);
        std::string item;

        while (std::getline(stream, item, ','))
        {
            std::size_t begin = 0;
            while (begin < item.size() && (item[begin] == ' ' || item[begin] == '\t'))
            {
                ++begin;
            }
            std::size_t end = item.size();
            while (end > begin && (item[end - 1] == ' ' || item[end - 1] == '\t'))
            {
                --end;
            }
            if (end > begin)
            {
                items.push_back(item.substr(begin, end - begin));
            }
        }
        return items;
    }

    // 选择日志输出：优先落盘，文件不可用时退回控制台并说明原因
    std::shared_ptr<sesame::ILogger> CreateLogger(const sesame::RuntimeConfig& config)
    {
        const sesame::LogLevel level = ParseLogLevel(config.logLevel);

        if (!config.logPath.empty())
        {
            auto fileLogger = std::make_shared<sesame::FileLogger>(level, config.logPath, true);
            if (fileLogger->IsOpen())
            {
                return fileLogger;
            }

            auto consoleLogger = std::make_shared<sesame::ConsoleLogger>(level);
            consoleLogger->Write(sesame::LogLevel::Warn, "main",
                                 "file logger unavailable (" + fileLogger->GetOpenError() +
                                     "), falling back to console");
            return consoleLogger;
        }

        return std::make_shared<sesame::ConsoleLogger>(level);
    }

    // 生成每条消息的追踪标识，用于把一次处理的完整日志串起来
    // 把历史文本里的 data URI 换成短占位符。
    // 历史会重复进入每一次请求，留着完整 base64 会让请求体无限膨胀
    // （实测一条 280 KB 的图在历史里待着，单次请求就到了 20 万 token）。

    // 找到 ffmpeg 可执行文件：优先环境变量，其次常见安装位置
    std::string ResolveFfmpegPath()
    {
        const char* fromEnvironment = std::getenv("SESAME_FFMPEG_PATH");
        if (fromEnvironment != nullptr && *fromEnvironment != '\0')
        {
            return std::string(fromEnvironment);
        }

        const char* candidates[] = {
            "C:\\Users\\Admin\\AppData\\Local\\Microsoft\\WinGet\\Links\\ffmpeg.exe",
            "ffmpeg.exe",
        };
        for (const char* candidate : candidates)
        {
            std::error_code code;
            if (std::filesystem::exists(std::filesystem::u8path(candidate), code))
            {
                return std::string(candidate);
            }
        }
        return std::string();
    }


    // 把 data URI 落成本地文件，返回 file:// 路径。
    // 上下文里只放路径，图片数据不进请求体；需要视觉理解时由工具层再读文件。

    // 按 MIME 类型找到 GDI+ 编码器的 CLSID
    bool ResolveImageEncoder(const wchar_t* mimeType, CLSID* result)
    {
        UINT count = 0;
        UINT size = 0;
        if (Gdiplus::GetImageEncodersSize(&count, &size) != Gdiplus::Ok || size == 0)
        {
            return false;
        }

        std::vector<std::uint8_t> buffer(size);
        Gdiplus::ImageCodecInfo* codecs =
            reinterpret_cast<Gdiplus::ImageCodecInfo*>(buffer.data());
        if (Gdiplus::GetImageEncoders(count, size, codecs) != Gdiplus::Ok)
        {
            return false;
        }

        for (UINT index = 0; index < count; ++index)
        {
            if (wcscmp(codecs[index].MimeType, mimeType) == 0)
            {
                *result = codecs[index].Clsid;
                return true;
            }
        }
        return false;
    }

    int RunLlmSelfTest(const sesame::RuntimeConfig& config,
                       const std::shared_ptr<sesame::ILogger>& logger)
    {
        const std::string apiKey = sesame::DeepSeekClient::ResolveApiKey(config.llmApiKeyEnv);
        if (apiKey.empty())
        {
            logger->Write(sesame::LogLevel::Fatal, "selftest",
                          "missing api key in environment variable " + config.llmApiKeyEnv);
            return 1;
        }

        sesame::DeepSeekClient client(config, apiKey, logger);
        sesame::ToolRegistry registry;
        sesame::GetTimeTool timeTool;
        registry.Register(&timeTool);

        sesame::AgentLoop agentLoop(client, registry, config, logger);

        const sesame::PromptBuilder promptBuilder(
            "你是一个简洁的中文助手，回答不超过三十个字。", EXTRA_RULES);
        const std::string systemPrompt = promptBuilder.BuildSystemPrompt();

        const sesame::MessageTarget target(sesame::TargetKind::Group, 1023401706);
        const sesame::ToolContext context(target, 0);

        logger->Write(sesame::LogLevel::Info, "selftest",
                      "tools registered=" + std::to_string(registry.GetCount()));

        const sesame::AgentResult first =
            agentLoop.Run(context, systemPrompt, {}, "现在几点了？直接告诉我时间。");
        logger->Write(first.succeeded ? sesame::LogLevel::Info : sesame::LogLevel::Error,
                      "selftest",
                      "run1 succeeded=" + std::string(first.succeeded ? "true" : "false") +
                          " steps=" + std::to_string(first.steps) +
                          " toolCalls=" + std::to_string(first.toolCallCount));
        if (!first.succeeded)
        {
            logger->Write(sesame::LogLevel::Error, "selftest",
                          "run1 failure: " + first.failureReason);
            return 1;
        }
        logger->Write(sesame::LogLevel::Info, "selftest", "run1 reply: " + first.finalText);
        return 0;
    }

    // 发送自检模式：连上协议端后主动发一条消息，用于验证出站链路
    int RunSendSelfTest(const sesame::RuntimeConfig& config,
                        const std::shared_ptr<sesame::ILogger>& logger)
    {
        const std::string targetText =
            sesame::ConfigManager::ReadEnvironment("SESAME_SEND_TARGET", std::string());
        const std::string messageText =
            sesame::ConfigManager::ReadEnvironment("SESAME_SEND_TEXT", std::string("ping"));

        if (targetText.empty())
        {
            logger->Write(sesame::LogLevel::Fatal, "selftest",
                          "SESAME_SEND_TARGET is required, for example 1023401706");
            return 1;
        }

        std::int64_t targetNumber = 0;
        try
        {
            targetNumber = std::stoll(targetText);
        }
        catch (...)
        {
            logger->Write(sesame::LogLevel::Fatal, "selftest", "invalid SESAME_SEND_TARGET");
            return 1;
        }

        sesame::OneBotClientTransport transport(config, logger);
        if (!transport.Start())
        {
            logger->Write(sesame::LogLevel::Fatal, "selftest", "cannot connect to protocol side");
            return 1;
        }

        // 给协议端一点时间完成会话初始化
        std::this_thread::sleep_for(std::chrono::milliseconds(600));

        sesame::BotMessageTracker tracker;
        sesame::OneBotMessageSender sender(transport, logger, &tracker);
        const sesame::MessageTarget target(sesame::TargetKind::Group, targetNumber);

        logger->Write(sesame::LogLevel::Info, "selftest",
                      "sending to group " + std::to_string(targetNumber) + ": " + messageText);

        const bool delivered = sender.SendText(target, messageText);
        logger->Write(delivered ? sesame::LogLevel::Info : sesame::LogLevel::Error, "selftest",
                      std::string("send result: ") + (delivered ? "delivered" : "failed") +
                          ", trackedMessages=" + std::to_string(tracker.GetCount()));

        transport.Stop();
        return delivered ? 0 : 1;
    }

    // 主流程：装配运行时、传输层、唤醒策略与 Agent，进入监听循环
    int Run()
    {
        sesame::ConfigManager configManager;
        // GDI+ 用于图片压缩，必须在使用前初始化；用 RAII 保证退出时关闭
        struct GdiplusSession
        {
            GdiplusSession()
            {
                Gdiplus::GdiplusStartupInput input;
                started = (Gdiplus::GdiplusStartup(&token, &input, nullptr) ==
                           Gdiplus::Ok);
            }

            ~GdiplusSession()
            {
                if (started)
                {
                    Gdiplus::GdiplusShutdown(token);
                }
            }

            ULONG_PTR token = 0;
            bool started = false;
        };
        const GdiplusSession gdiplusSession;

        const sesame::RuntimeConfig config = configManager.Load();

        auto logger = CreateLogger(config);

        if (sesame::ConfigManager::ReadEnvironment("SESAME_SELFTEST", std::string()) == "llm")
        {
            return RunLlmSelfTest(config, logger);
        }

        if (sesame::ConfigManager::ReadEnvironment("SESAME_SELFTEST", std::string()) == "send")
        {
            return RunSendSelfTest(config, logger);
        }

        sesame::BotRuntime runtime(config, logger);
        const sesame::StartupReport report = runtime.Start();
        if (!report.succeeded)
        {
            logger->Write(sesame::LogLevel::Fatal, "main",
                          "startup failed: " + report.failureReason);
            return 1;
        }

        // 人设从文件加载，失败时使用内置回退并保留诊断信息
        sesame::PersonaProvider persona(config.personaDirectory, config.personaName,
                                        FALLBACK_PERSONA);
        try
        {
            if (persona.Load())
            {
                logger->Write(sesame::LogLevel::Info, "main",
                              "persona loaded: " + persona.GetActiveName() + " from " +
                                  persona.GetSourcePath());
            }
            else
            {
                logger->Write(sesame::LogLevel::Warn, "main",
                              "persona fallback in use: " + persona.GetFailureReason());
            }
        }
        catch (const std::exception& error)
        {
            // 角色卡目录异常不应该让整个进程起不来
            logger->Write(sesame::LogLevel::Error, "main",
                          std::string("persona load error: ") + error.what());
        }

        const sesame::PromptBuilder promptBuilder(persona.GetText(), EXTRA_RULES);
        const std::string systemPrompt = promptBuilder.BuildSystemPrompt();

        // 传输层按配置选择方向：server 等协议端反连，client 主动连协议端，两者共用同一套协议解析
        std::unique_ptr<sesame::IOneBotTransport> transport;
        if (config.oneBotMode == "client")
        {
            transport = std::make_unique<sesame::OneBotClientTransport>(config, logger);
            logger->Write(sesame::LogLevel::Info, "main",
                          "onebot mode=client target=" + config.oneBotClientUrl);
        }
        else
        {
            transport = std::make_unique<sesame::OneBotTransport>(config, logger);
            logger->Write(sesame::LogLevel::Info, "main",
                          "onebot mode=server listen=" + config.listenHost + ":" +
                              std::to_string(config.listenPort));
        }

        sesame::BotMessageTracker tracker;
        sesame::OneBotMessageSender sender(*transport, logger, &tracker);

        // 持久化存储：路径为空时整体禁用，不阻塞主流程
        sesame::SqliteStore store(logger);
        if (!config.storagePath.empty())
        {
            if (!store.Open(config.storagePath))
            {
                logger->Write(sesame::LogLevel::Warn, "main",
                              "persistence disabled: " + store.GetLastError());
            }
        }

        // 已从存储恢复过历史的会话集合，保证每个会话只恢复一次

        // 渲染后的存储交给运行时，供主动回合等后台任务读取历史
        runtime.SetStore(store.IsOpen() ? &store : nullptr);

        // 通用调度器：内置主动回合与插件定时任务共用同一套机制
        sesame::TaskScheduler scheduler(logger);

        // 通用 HTTP 客户端：插件访问外部服务时使用
        sesame::WinHttpClient httpClient(logger, config.httpTimeoutSeconds);


        sesame::ToolRegistry registry;
        sesame::SendTextTool sendTextTool(sender, logger);
        sesame::GetTimeTool timeTool;
        sesame::MentionTool mentionTool(sender);
        sesame::ReplyTool replyTool(sender);
        using WorkspaceOperation = sesame::WorkspaceTool::Operation;
        sesame::WorkspaceTool listWorkspace(WorkspaceOperation::List);
        sesame::WorkspaceTool readWorkspace(WorkspaceOperation::Read);
        sesame::WorkspaceTool writeWorkspace(WorkspaceOperation::Write);
        registry.Register(&sendTextTool);
        registry.Register(&timeTool);
        registry.Register(&mentionTool);
        registry.Register(&replyTool);
        registry.Register(&listWorkspace);
        registry.Register(&readWorkspace);
        registry.Register(&writeWorkspace);

        sesame::WakeupPolicyConfig wakeupConfig;
        wakeupConfig.wakeWords = SplitCommaList(config.wakeWords);
        wakeupConfig.continuationWindowSeconds = config.continuationWindowSeconds;
        wakeupConfig.gateOnContinuation = config.gateOnContinuation;

        // 模型客户端先于唤醒策略创建：窗口内的语义判定需要复用同一客户端
        const std::string apiKey = sesame::DeepSeekClient::ResolveApiKey(config.llmApiKeyEnv);
        if (apiKey.empty())
        {
            logger->Write(sesame::LogLevel::Warn, "main",
                          "api key missing, model calls will fail: " + config.llmApiKeyEnv);
        }
        sesame::DeepSeekClient client(config, apiKey, logger);

        // 联网搜索：对模型是普通工具，工具内部另发一次只带服务端搜索工具的请求，
        // 真正联网的仍是 DeepSeek 服务端搜索（免费，只计 token）
        std::string searchBaseUrl = config.llmBaseUrl;
        while (!searchBaseUrl.empty() && searchBaseUrl.back() == '/')
        {
            searchBaseUrl.pop_back();
        }
        sesame::WebSearchTool webSearchTool(httpClient, apiKey, searchBaseUrl,
                                            config.llmModel, logger);
        sesame::ReadUrlTool readUrlTool(httpClient, apiKey, searchBaseUrl, config.llmModel,
                                        logger);
        registry.Register(&webSearchTool);
        registry.Register(&readUrlTool);
        logger->Write(sesame::LogLevel::Info, "main",
                      std::string("web tools registered: web_search, read_url (base=") +
                          searchBaseUrl + " model=" + config.llmModel + ")");

        sesame::ModelProviders models(config, sesame::ConfigDirectory() / "model-providers.json", logger);
        sesame::LlmSemanticGate semanticGate(client, logger, &models);
        sesame::WakeupPolicy wakeupPolicy(wakeupConfig, tracker, &semanticGate);

        // 角色标记按实际发言者核验，在本轮用户消息末尾传达。
        sesame::RoleMarker roleMarker(SplitCommaList(config.masterIds),
                                     SplitCommaList(config.adminIds));
        logger->Write(sesame::LogLevel::Info, "main",
                      "role markers: masters=" + std::to_string(roleMarker.GetMasterCount()) +
                          " admins=" + std::to_string(roleMarker.GetAdminCount()));

        // 加载插件：插件注册的工具会追加到同一工具表，与内置工具并列
        sesame::PluginHost pluginHost(registry, logger, transport.get(), &scheduler, &httpClient,
                                     &client, nullptr, config.visionMaxImageBytes,
                                     store.IsOpen() ? &store : nullptr, &models);
        const std::size_t loadedPlugins = pluginHost.LoadDirectory(config.pluginDirectory);

        // 外部 MCP 服务器：宿主自己的能力，不经过插件；工具与内置、插件工具并列进同一张表
        if (!config.mcpConfigWarning.empty())
        {
            logger->Write(sesame::LogLevel::Warn, "mcp", config.mcpConfigWarning);
        }
        sesame::McpToolProvider mcpProvider(config.mcpServers, logger);
        const std::size_t mcpTools = mcpProvider.StartAndRegister(registry);

        logger->Write(sesame::LogLevel::Info, "main",
                      "tools registered=" + std::to_string(registry.GetCount()) +
                          " plugins loaded=" + std::to_string(loadedPlugins) +
                          " mcp tools=" + std::to_string(mcpTools) +
                          " wakeWords=" + std::to_string(wakeupConfig.wakeWords.size()) +
                          " semanticGate=" + (models.Snapshot().chatReady ? "on" : "off"));

        sesame::AgentLoop agentLoop(client, registry, config, logger, &models, &pluginHost);


        // 每轮提示：框架内置能力 + 插件登记的能力
        std::vector<std::string> promptHints = pluginHost.GetPromptHints();
        promptHints.push_back(
            "当前会话有独立工作区：workspace_list 列文件、workspace_read 读文本、"
            "workspace_write 保存文本，路径用相对于当前工作区的写法。");

        if (registry.Find("yt_ytdlp_download_video") && registry.Find("broadcast_content_to_group"))
        {
            promptHints.push_back(
                "用户要求把网页上的视频本体发群时，用 yt_ytdlp_download_video 下载，"
                "再把实际文件路径作为 video 段交给 broadcast_content_to_group；"
                "只有视频段发送成功后才确认已发视频。");
        }

        // 联网搜索由 DeepSeek 服务端执行，这里只告诉模型它有这个能力
        if (config.webSearchEnabled)
        {
            promptHints.push_back(
                "能联网：需要最新消息、具体事实、你不确定的事就直接搜，不用猜；"
                "用户给出链接时你可以直接读那个页面");
        }

        // MCP 工具由宿主直接接入，模型需要知道这批名字存在
        const std::string mcpHint = mcpProvider.BuildHint();
        if (!mcpHint.empty())
        {
            promptHints.push_back(mcpHint);
        }

        agentLoop.SetExtraHints(promptHints);

        // 动态提示：每轮按发言人现算，例如发言者档案与其和机器人的关系
        agentLoop.SetDynamicHintProvider(
            [&pluginHost, &mcpProvider](const sesame::ToolContext& toolContext) {
                auto hints = pluginHost.BuildDynamicHints(toolContext);
                auto downloads = mcpProvider.BuildDownloadHints(toolContext);
                for (auto& download : downloads)
                {
                    hints.push_back(std::move(download));
                }
                return hints;
            });

        // 用户消息级提示：追加在本轮消息末尾，用于"这轮先试试某工具"这类催促
        agentLoop.SetUserHintProvider(
            [&pluginHost, &roleMarker](const sesame::ToolContext& toolContext) {
                auto hints = pluginHost.BuildUserHints(toolContext);
                hints.push_back(
                    "<mention_hint>要真正艾特人时，用 mention(qq, text) 发完整一句话。"
                    "历史里的 @QQ号是供阅读的标记，在正文手打 @ 不会触发艾特。"
                    "工具发送成功就完成这项要求，只有其他未完成的要求才继续。</mention_hint>");
                std::string roleHint = roleMarker.BuildHint(toolContext.GetSenderNumber());
                if (!roleHint.empty())
                {
                    hints.push_back(std::move(roleHint));
                }
                return hints;
            });

        if (!promptHints.empty())
        {
            logger->Write(sesame::LogLevel::Info, "main",
                          "prompt hints from plugins: " +
                              std::to_string(promptHints.size()));
        }

        sesame::OneBotMessageLookup messageLookup(*transport, logger);
        const auto fetchMessage = [&](std::int64_t messageId) {
            return messageLookup.FetchMessage(messageId);
        };
        const auto fetchForward = [&](const std::string& id, std::size_t maxEntries) {
            return messageLookup.FetchForward(id, maxEntries);
        };

        // 主动回合：作为调度器上的内置任务，按固定节奏让模型自己判断要不要说话
        sesame::ProactiveScheduler proactive(config, agentLoop, sender, runtime, logger,
            [&](std::int64_t messageId) { return fetchMessage(messageId).quote; },
            fetchForward);
        const bool proactiveStarted = proactive.Start(scheduler, systemPrompt);
        logger->Write(sesame::LogLevel::Info, "main",
                      std::string("proactive scheduler=") +
                          (proactiveStarted ? "on" : "off") +
                          " targets=" + std::to_string(proactive.GetTargetCount()) +
                          " scheduledTasks=" + std::to_string(scheduler.GetTaskCount()));

        sesame::InboundMessageHandler inbound(config, runtime, store, wakeupPolicy, roleMarker,
            agentLoop, sender, *logger, systemPrompt, fetchMessage, fetchForward,
            [&](const sesame::InboundEvent& event, bool continuation, const std::string& reply) {
                pluginHost.NotifyTurn(event, continuation, reply);
            });
        sesame::IMessageSource& messageSource = *transport;
        messageSource.SetEventHandler([&inbound](const sesame::InboundEvent& event) {
            inbound.Handle(event);
        });

        if (!messageSource.Start())
        {
            logger->Write(sesame::LogLevel::Fatal, "main", "transport start failed");
            return 1;
        }

        logger->Write(sesame::LogLevel::Info, "main",
                      std::string("transport state: ") +
                          StateToText(messageSource.GetState()));

        // WebUI 控制台：只监听本机，暴露状态与少量安全操作
        std::unique_ptr<sesame::WebUiApi> webApi;
        std::unique_ptr<sesame::HttpServer> webUi;
        if (config.webUiEnabled)
        {
            webUi = std::make_unique<sesame::HttpServer>("127.0.0.1", config.webUiPort, logger);

            webApi = std::make_unique<sesame::WebUiApi>(
                config, runtime, registry, pluginHost, messageSource, persona, sender, logger, models);
            webApi->RegisterRoutes(*webUi);
            pluginHost.RegisterWebRoutes(*webUi);
            webUi->SetStaticRoot(config.webUiDirectory);
            if (!config.webUiToken.empty())
            {
                webUi->SetAccessToken(config.webUiToken);
            }

            if (!webUi->Start())
            {
                logger->Write(sesame::LogLevel::Warn, "main",
                              "webui failed to start on port " +
                                  std::to_string(config.webUiPort) +
                                  ", continuing without it");
                webUi.reset();
            }
            else
            {
                logger->Write(sesame::LogLevel::Info, "main",
                              "webui available at http://127.0.0.1:" +
                                  std::to_string(config.webUiPort));
            }
        }

        wchar_t signalPath[32767];
        const auto signalLength = GetEnvironmentVariableW(
            L"SESAME_CONSOLE_STOP_FILE", signalPath, static_cast<DWORD>(std::size(signalPath)));
        const std::filesystem::path stopFile = signalLength > 0 && signalLength < std::size(signalPath)
            ? std::filesystem::path(signalPath) : std::filesystem::path{};
        const auto deadline = config.runSeconds == 0 ? std::chrono::steady_clock::time_point::max()
            : std::chrono::steady_clock::now() + std::chrono::seconds(config.runSeconds);
        if (config.runSeconds == 0)
            logger->Write(sesame::LogLevel::Info, "main", "running until interrupted");
        while (std::chrono::steady_clock::now() < deadline &&
               (config.runSeconds != 0 || messageSource.GetState() != sesame::TransportState::Stopped))
        {
            std::error_code error;
            if (!stopFile.empty() && std::filesystem::is_regular_file(stopFile, error))
            {
                logger->Write(sesame::LogLevel::Info, "main", "stop requested by console");
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(config.runSeconds == 0 ? 500 : 200));
        }

        logger->Write(sesame::LogLevel::Info, "main",
                      "sessions=" + std::to_string(runtime.GetSessionCount()) +
                          " trackedBotMessages=" + std::to_string(tracker.GetCount()) +
                          " connections=" +
                          std::to_string(messageSource.GetConnectedAccounts().size()));

        if (webUi)
        {
            webUi->Stop();
        }
        proactive.Stop(scheduler);
        scheduler.Stop();
        messageSource.Stop();
        runtime.Stop();
        logger->Write(sesame::LogLevel::Info, "main", "shutdown complete");
        return 0;
    }
}

int main()
{
    try
    {
        return Run();
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
